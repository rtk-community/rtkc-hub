// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la lecture des requêtes (src/http/requete.c) : chaque règle observée sur l'actuel
// (docs/contrats/ntrip.md, sondes p1, p9, p19, p22, p23).

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "http/requete.h"

[[nodiscard]] static enum http_resultat ligne(struct http_requete *r, const char *t)
{
	return http_lire_ligne_requete(r, t, strlen(t));
}

// En-tête depuis un texte constant (copié : la ligne est modifiée sur place).
[[nodiscard]] static enum http_resultat entete(struct http_requete *r, const char *t, const char *xff,
					       const char **valeur)
{
	size_t n = strlen(t);
	static char tampon[1024];
	memcpy(tampon, t, n + 1);
	return http_lire_entete(r, tampon, n, 200, xff, valeur);
}

static void essai_ligne_de_requete(void)
{
	struct http_requete r;
	http_requete_init(&r);
	VERIFIE_ENTIERS(ligne(&r, "GET / HTTP/1.1"), HTTP_OK);
	VERIFIE_CHAINES(r.methode, "GET");
	VERIFIE_CHAINES(r.uri, "/");
	VERIFIE_CHAINES(r.protocole, "HTTP/1.1");
	VERIFIE_ENTIERS(r.nb_mots, 3);
	// Deux mots : HTTP/0.9 (p1, banc 07 e12).
	VERIFIE_ENTIERS(ligne(&r, "SOURCE /BASE1"), HTTP_OK);
	VERIFIE_CHAINES(r.protocole, "HTTP/0.9");
	VERIFIE_ENTIERS(r.nb_mots, 2);
	// Tabulation comme séparateur (p19).
	VERIFIE_ENTIERS(ligne(&r, "GET\t/\tHTTP/1.1"), HTTP_OK);
	VERIFIE_CHAINES(r.uri, "/");
	// Troisième mot quelconque (p19 « GET / FOO », banc 07 e3 « HTTP/9.9 »).
	VERIFIE_ENTIERS(ligne(&r, "GET / FOO"), HTTP_OK);
	VERIFIE_CHAINES(r.protocole, "FOO");
	// Refus (400 sans journal d'accès) : un mot, vide, mots vides, quatre mots, espace finale.
	VERIFIE_ENTIERS(ligne(&r, "GET"), HTTP_400);
	VERIFIE_ENTIERS(ligne(&r, "SOURCE"), HTTP_400);
	VERIFIE_ENTIERS(ligne(&r, ""), HTTP_400);
	VERIFIE_ENTIERS(ligne(&r, "GET  /  HTTP/1.1"), HTTP_400);
	VERIFIE_ENTIERS(ligne(&r, "GET / HTTP/1.1 extra"), HTTP_400);
	VERIFIE_ENTIERS(ligne(&r, "GET / HTTP/1.1 "), HTTP_400);
	VERIFIE_ENTIERS(ligne(&r, "SOURCE  pw  /BASE3"), HTTP_400);
	// Octet nul : la ligne s'arrête là (banc 07 e9 : « GET / » puis HTTP/0.9).
	static const char nul[] = "GET /\0BASE1 HTTP/1.1";
	VERIFIE_ENTIERS(http_lire_ligne_requete(&r, nul, sizeof nul - 1), HTTP_OK);
	VERIFIE_CHAINES(r.uri, "/");
	VERIFIE_CHAINES(r.protocole, "HTTP/0.9");
	http_requete_liberer(&r);
	VERIFIE(r.ligne == nullptr);
}

static void essai_entetes_ntrip(void)
{
	struct http_requete r;
	const char *v;
	http_requete_init(&r);
	VERIFIE_ENTIERS(entete(&r, "User-Agent: curl/8", nullptr, &v), HTTP_OK);
	VERIFIE(!r.ua_ntrip);
	// « ntrip » n'importe où, casse indifférente (p19 : xNTRIP, curl ntrip, Ntrip ; pas NTRI).
	VERIFIE_ENTIERS(entete(&r, "User-Agent: NTRI", nullptr, &v), HTTP_OK);
	VERIFIE(!r.ua_ntrip);
	VERIFIE_ENTIERS(entete(&r, "X-User-Agent: NTRIP x", nullptr, &v), HTTP_OK);
	VERIFIE(!r.ua_ntrip);
	VERIFIE_ENTIERS(entete(&r, "User-Agent : NTRIP x", nullptr, &v), HTTP_OK); // nom « User-Agent  »
	VERIFIE(!r.ua_ntrip);
	VERIFIE_ENTIERS(entete(&r, "user-agent:curl ntrip", nullptr, &v), HTTP_OK);
	VERIFIE(r.ua_ntrip);
	VERIFIE_CHAINES(r.user_agent, "curl ntrip");
	// Un User-Agent ultérieur sans « ntrip » ne l'annule pas (p19 : NTRIP puis curl).
	VERIFIE_ENTIERS(entete(&r, "User-Agent: curl", nullptr, &v), HTTP_OK);
	VERIFIE(r.ua_ntrip);
	// Ntrip-Version : valeur sans blancs, casse indifférente, exacte.
	VERIFIE_ENTIERS(entete(&r, "Ntrip-Version: Ntrip/2.0x", nullptr, &v), HTTP_OK);
	VERIFIE(!r.ntrip_v2);
	VERIFIE_ENTIERS(entete(&r, "Ntrip-Version: Ntrip/1.0", nullptr, &v), HTTP_OK);
	VERIFIE(!r.ntrip_v2);
	VERIFIE_ENTIERS(entete(&r, "ntrip-version:\t NTRIP/2.0 ", nullptr, &v), HTTP_OK);
	VERIFIE(r.ntrip_v2);
	VERIFIE_ENTIERS(entete(&r, "Ntrip-Version: Ntrip/1.0", nullptr, &v), HTTP_OK);
	VERIFIE(r.ntrip_v2);
	// Lignes admises sans effet : continuation, valeur vide, nom vide.
	VERIFIE_ENTIERS(entete(&r, " X: y", nullptr, &v), HTTP_OK);
	VERIFIE_ENTIERS(entete(&r, "X:", nullptr, &v), HTTP_OK);
	VERIFIE_ENTIERS(entete(&r, ": x", nullptr, &v), HTTP_OK);
	// Sans « : » : 400 (banc 07 e10).
	VERIFIE_ENTIERS(entete(&r, "En-tete sans deux-points", nullptr, &v), HTTP_400);
	// Transfer-Encoding.
	VERIFIE_ENTIERS(entete(&r, "Transfer-Encoding: gzip", nullptr, &v), HTTP_OK);
	VERIFIE(!r.chunked);
	VERIFIE_ENTIERS(entete(&r, "Transfer-Encoding: Chunked", nullptr, &v), HTTP_OK);
	VERIFIE(r.chunked);
	// Ntrip-GGA gardé.
	VERIFIE_ENTIERS(entete(&r, "Ntrip-GGA: $GPGGA,1*00", nullptr, &v), HTTP_OK);
	VERIFIE_CHAINES(r.ntrip_gga, "$GPGGA,1*00");
	http_requete_liberer(&r);
}

static void essai_content_length(void)
{
	struct http_requete r;
	const char *v;
	http_requete_init(&r);
	VERIFIE_ENTIERS(entete(&r, "Content-Length: 200", nullptr, &v), HTTP_OK); // maximum 200 : admis
	VERIFIE_ENTIERS(entete(&r, "Content-Length: abc", nullptr, &v), HTTP_OK); // atoi : 0 (p19)
	VERIFIE_ENTIERS(r.content_length, 0);
	VERIFIE_ENTIERS(entete(&r, "Content-Length: 12abc", nullptr, &v), HTTP_OK);
	VERIFIE_ENTIERS(r.content_length, 12);
	VERIFIE_ENTIERS(entete(&r, "Content-Length: 201", nullptr, &v), HTTP_413);
	VERIFIE_ENTIERS(entete(&r, "Content-Length: 999999", nullptr, &v), HTTP_413); // banc 07 e7
	VERIFIE_ENTIERS(r.content_length, 999999);
	VERIFIE_ENTIERS(entete(&r, "Content-Length: -1", nullptr, &v), HTTP_413); // banc 07 e8
	VERIFIE_ENTIERS(r.content_length, -1);
	// 10^12 replié sur 32 bits comme l'actuel (p9 : « Content-Length -727379968 »).
	VERIFIE_ENTIERS(entete(&r, "Content-Length: 1000000000000", nullptr, &v), HTTP_413);
	VERIFIE_ENTIERS(r.content_length, -727379968);
	http_requete_liberer(&r);
}

static void essai_authorization_et_xff(void)
{
	struct http_requete r;
	const char *v;
	http_requete_init(&r);
	// Le dernier Authorization compte (p23).
	VERIFIE_ENTIERS(entete(&r, "Authorization: Basic eDp5", nullptr, &v), HTTP_OK);
	VERIFIE_ENTIERS(entete(&r, "Authorization: Basic YmFzZTE6cHc=", nullptr, &v), HTTP_OK);
	VERIFIE_CHAINES(r.authorization, "Basic YmFzZTE6cHc=");
	VERIFIE_ENTIERS(r.longueur_authorization, 18);
	// En-tête d'adresse : nom donné par l'appelant, casse indifférente (p22).
	VERIFIE_ENTIERS(entete(&r, "x-forwarded-for: 10.0.0.1, 127.0.0.9 ", "X-Forwarded-For", &v), HTTP_XFF);
	VERIFIE_CHAINES(v, "10.0.0.1, 127.0.0.9");
	VERIFIE_ENTIERS(entete(&r, "X-Forwarded-For: 1.2.3.4", nullptr, &v), HTTP_OK);
	char a[64];
	VERIFIE(http_xff_dernier("10.0.0.1, 127.0.0.9", a, sizeof a));
	VERIFIE_CHAINES(a, "127.0.0.9");
	VERIFIE(http_xff_dernier("127.0.0.9", a, sizeof a));
	VERIFIE_CHAINES(a, "127.0.0.9");
	VERIFIE(!http_xff_dernier("1.2.3.4, ", a, sizeof a));
	VERIFIE(!http_xff_dernier("", a, sizeof a));
	VERIFIE(!http_xff_dernier("0123456789", a, 4));
	http_requete_liberer(&r);
}

static void essai_nombre_d_entetes(void)
{
	struct http_requete r;
	const char *v;
	http_requete_init(&r);
	for (int k = 0; k < HTTP_ENTETES_MAX; k++) {
		VERIFIE_ENTIERS(entete(&r, "X: y", nullptr, &v), HTTP_OK);
	}
	VERIFIE_ENTIERS(entete(&r, "X: y", nullptr, &v), HTTP_431); // écart voulu : borne à 100
	http_requete_liberer(&r);
}

static void essai_basic(void)
{
	char *u;
	char *p;
	size_t l;
	VERIFIE(http_basic_decoder("Basic YmFzZTE6bW90ZGVwYXNzZS1iYXNlMQ==", &u, &p, &l));
	VERIFIE_CHAINES(u, "base1");
	VERIFIE_CHAINES(p, "motdepasse-base1");
	VERIFIE_ENTIERS(l, 16);
	http_identifiants_liberer(u, p, l);
	VERIFIE(http_basic_decoder("basic eDp5", &u, &p, &l)); // schéma en minuscules (p23)
	VERIFIE_CHAINES(u, "x");
	VERIFIE_CHAINES(p, "y");
	http_identifiants_liberer(u, p, l);
	VERIFIE(http_basic_decoder("Basic Ojo=", &u, &p, &l)); // « :: » : utilisateur vide, mdp « : »
	VERIFIE_CHAINES(u, "");
	VERIFIE_CHAINES(p, ":");
	http_identifiants_liberer(u, p, l);
	// « Can't decode Authorization » (banc 04 s7, s8 ; p23).
	VERIFIE(!http_basic_decoder("Basic !!!!", &u, &p, &l));
	VERIFIE(u == nullptr && p == nullptr);
	VERIFIE(!http_basic_decoder("Digest username=base3", &u, &p, &l));
	VERIFIE(!http_basic_decoder("Basic bW90ZGVwYXNzZS1iYXNlMQ==", &u, &p, &l)); // sans « : »
	VERIFIE(!http_basic_decoder("Basic YmFzZTE6bW90ZGVwYXNzZS1iYXNlMQ", &u, &p, &l)); // sans « = »
	VERIFIE(!http_basic_decoder("Basic ", &u, &p, &l));
	VERIFIE(!http_basic_decoder("Basic eDp5=", &u, &p, &l));
	VERIFIE(!http_basic_decoder("Basic eD=5", &u, &p, &l));
	VERIFIE(!http_basic_decoder("Basic AHg6eQ==", &u, &p, &l)); // octet nul décodé
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_ligne_de_requete);
	ESSAI(essai_entetes_ntrip);
	ESSAI(essai_content_length);
	ESSAI(essai_authorization_et_xff);
	ESSAI(essai_nombre_d_entetes);
	ESSAI(essai_basic);
	return harnais_bilan();
}
