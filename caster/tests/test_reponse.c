// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais des réponses (src/ntrip/reponse.c), octet pour octet contre les transcriptions de
// l'actuel (banc 01, 02, 07 ; docs/contrats/ntrip.md, sourcetable.md).

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "journal/journal.h"
#include "ntrip/reponse.h"

static const char date[] = "Fri, 27 Nov 2026 20:02:44 GMT";

static void essai_date_et_forme(void)
{
	char d[REPONSE_DATE_MAX];
	reponse_date(1795809764, d, sizeof d); // 2026-11-27 20:02:44 UTC
	VERIFIE_CHAINES(d, date);
	reponse_date(0, d, sizeof d);
	VERIFIE_CHAINES(d, "Thu, 01 Jan 1970 00:00:00 GMT");
	VERIFIE_ENTIERS(reponse_forme(true, false), FORME_NTRIP1);
	VERIFIE_ENTIERS(reponse_forme(true, true), FORME_NTRIP2);
	VERIFIE_ENTIERS(reponse_forme(false, true), FORME_NTRIP2);
	VERIFIE_ENTIERS(reponse_forme(false, false), FORME_HTTP);
}

static void essai_erreurs(void)
{
	char t[512];
	size_t n = reponse_erreur(404, date, t, sizeof t);
	VERIFIE_CHAINES(t, "HTTP/1.1 404 Not Found\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 Nov 2026 "
			   "20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	static const struct {
		int code;
		const char *ligne;
	} cas[] = {{400, "HTTP/1.1 400 Bad Request\r\n"},
		   {401, "HTTP/1.1 401 Unauthorized\r\n"},
		   {409, "HTTP/1.1 409 Conflict\r\n"},
		   {413, "HTTP/1.1 413 Content Too Large\r\n"},
		   {431, "HTTP/1.1 431 Request Header Fields Too Large\r\n"},
		   {501, "HTTP/1.1 501 Not Implemented\r\n"}};
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		VERIFIE(reponse_erreur(cas[k].code, date, t, sizeof t) > 0);
		VERIFIE(strncmp(t, cas[k].ligne, strlen(cas[k].ligne)) == 0);
	}
	VERIFIE_ENTIERS(reponse_erreur(299, date, t, sizeof t), 0);
	VERIFIE_ENTIERS(reponse_erreur(400, date, t, 10), 0); // tampon trop petit
}

// Refus d'un rover (extension) : 401 avec WWW-Authenticate (RFC 7235), 403 sans.
static void essai_refus_rover(void)
{
	char t[512];
	size_t n = reponse_refus_rover(401, date, t, sizeof t);
	VERIFIE_CHAINES(t, "HTTP/1.1 401 Unauthorized\r\nServer: NTRIP rtk-community-caster/0.1.0\r\n"
			   "Date: Fri, 27 Nov 2026 20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\n"
			   "WWW-Authenticate: Basic realm=\"NTRIP\"\r\nConnection: close\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	n = reponse_refus_rover(403, date, t, sizeof t);
	VERIFIE_CHAINES(t, "HTTP/1.1 403 Forbidden\r\nServer: NTRIP rtk-community-caster/0.1.0\r\n"
			   "Date: Fri, 27 Nov 2026 20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	n = reponse_refus_rover(503, date, t, sizeof t); // session non comptable (mémoire)
	VERIFIE_CHAINES(t, "HTTP/1.1 503 Service Unavailable\r\nServer: NTRIP rtk-community-caster/0.1.0\r\n"
			   "Date: Fri, 27 Nov 2026 20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	VERIFIE_ENTIERS(reponse_refus_rover(299, date, t, sizeof t), 0);
	VERIFIE_ENTIERS(reponse_refus_rover(401, date, t, 20), 0);
}

static void essai_flux(void)
{
	char t[512];
	VERIFIE_ENTIERS(reponse_flux(FORME_NTRIP1, true, date, t, sizeof t), 14);
	VERIFIE_CHAINES(t, "ICY 200 OK\r\n\r\n");
	VERIFIE_ENTIERS(reponse_flux(FORME_NTRIP1, false, date, t, sizeof t), 14);
	VERIFIE(reponse_flux(FORME_NTRIP2, true, date, t, sizeof t) > 0);
	VERIFIE_CHAINES(t, "HTTP/1.1 200 OK\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 Nov 2026 20:02:44 "
			   "GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\nContent-Type: gnss/data\r\n"
			   "Cache-Control: no-store, no-cache, max-age=0\r\nPragma: no-cache\r\n\r\n");
	VERIFIE(reponse_flux(FORME_HTTP, false, date, t, sizeof t) > 0);
	VERIFIE_CHAINES(t, "HTTP/1.1 200 OK\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 Nov 2026 20:02:44 "
			   "GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n"
			   "Cache-Control: no-store, no-cache, max-age=0\r\nPragma: no-cache\r\n\r\n");
}

[[nodiscard]] static bool vivant(const char *mountpoint, void *contexte)
{
	const char *const *liste = contexte;
	for (; *liste != nullptr; liste++) {
		if (strcmp(*liste, mountpoint) == 0) {
			return true;
		}
	}
	return false;
}

// Réponse entière à la sourcetable, comme le service l'envoie : les en-têtes de la forme, puis le
// corps (le service confie les deux à libevent l'un après l'autre, et partage le corps entre les
// réponses en cours). Allouée, terminée par un octet nul, jamais nulle : si la mémoire manque,
// l'essai s'arrête là.
[[nodiscard]] static char *sourcetable_entiere(const struct sourcetable *st, void *contexte, enum reponse_forme forme,
					       size_t *longueur)
{
	char *corps;
	size_t lc;
	char tete[512];
	bool ok = reponse_sourcetable_corps(st, vivant, contexte, &corps, &lc);
	size_t lt = ok ? reponse_sourcetable_tete(forme, date, lc, tete, sizeof tete) : 0;
	char *t = lt == 0 ? nullptr : malloc(lt + lc + 1);
	VERIFIE(ok && lt > 0 && t != nullptr);
	if (t == nullptr) {
		exit(harnais_bilan());
	}
	memcpy(t, tete, lt);
	memcpy(t + lt, corps, lc + 1);
	free(corps);
	*longueur = lt + lc;
	return t;
}

static void essai_sourcetable(void)
{
	struct sourcetable st;
	struct erreur err;
	VERIFIE(sourcetable_lire_fichier("banc/config/rtkc/sourcetable.dat", &st, &err));
	// Banc 01 c1 : aucune source, NTRIP 1 : seule NEAR (virtuelle), 293 octets de corps.
	const char *aucune[] = {nullptr};
	char *t;
	size_t n;
	t = sourcetable_entiere(&st, aucune, FORME_NTRIP1, &n);
	static const char attendu[] =
		"SOURCETABLE 200 OK\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 Nov 2026 20:02:44 GMT\r\n"
		"Ntrip-Version: Ntrip/2.0\r\nContent-Length: 293\r\nContent-Type: text/plain\r\nConnection: close\r\n"
		"\r\n"
		"CAS;banc.invalid;2101;Banc;Banc;0;FRA;48.85;2.35;0.0.0.0;0;http://banc.invalid/\r\n"
		"NET;BANC;Banc;B;N;http://banc.invalid;http://banc.invalid;banc@banc.invalid;none\r\n"
		"STR;NEAR;Base la plus proche;RTCM 3.3;1004(1),1005(10),1077(1);2;GPS;BANC;FRA;46.00;2.00;1;0;Banc;"
		"none;B;N;9600;\r\n"
		"ENDSOURCETABLE\r\n";
	VERIFIE_CHAINES(t, attendu);
	VERIFIE_ENTIERS(n, sizeof attendu - 1);
	free(t);
	// NTRIP 2 et HTTP : ligne d'état et Content-Type.
	t = sourcetable_entiere(&st, aucune, FORME_NTRIP2, &n);
	VERIFIE(strncmp(t, "HTTP/1.1 200 OK\r\n", 17) == 0);
	VERIFIE(strstr(t, "Content-Type: gnss/sourcetable\r\n") != nullptr);
	free(t);
	t = sourcetable_entiere(&st, aucune, FORME_HTTP, &n);
	VERIFIE(strncmp(t, "HTTP/1.1 200 OK\r\n", 17) == 0);
	VERIFIE(strstr(t, "Content-Type: text/plain\r\n") != nullptr);
	free(t);
	// Banc 02 t1 : trois bases vivantes, 599 octets de corps, ordre des octets.
	const char *trois[] = {"BASE3", "BASE1", "BASE2", "INCONNUE", nullptr};
	t = sourcetable_entiere(&st, trois, FORME_NTRIP1, &n);
	VERIFIE(strstr(t, "Content-Length: 599\r\n") != nullptr);
	const char *b1 = strstr(t, "STR;BASE1;");
	const char *b2 = strstr(t, "STR;BASE2;");
	const char *b3 = strstr(t, "STR;BASE3;");
	const char *near = strstr(t, "STR;NEAR;");
	VERIFIE(b1 != nullptr && b2 != nullptr && b3 != nullptr && near != nullptr);
	VERIFIE(b1 < b2 && b2 < b3 && b3 < near);
	VERIFIE(strstr(t, "SSR1") == nullptr);
	// Le corps seul (partagé par le service entre les réponses en cours) : sa longueur est celle
	// qu'annoncent les en-têtes ; il est terminé ; il ne dépend pas de la forme de la réponse.
	char *corps;
	size_t lc;
	char tete[512];
	VERIFIE(reponse_sourcetable_corps(&st, vivant, trois, &corps, &lc));
	VERIFIE_ENTIERS(lc, 599);
	size_t lt = reponse_sourcetable_tete(FORME_NTRIP1, date, lc, tete, sizeof tete);
	VERIFIE(lt > 0 && lt + lc == n && memcmp(t, tete, lt) == 0 && memcmp(t + lt, corps, lc) == 0);
	VERIFIE(corps[lc] == '\0' && strcmp(corps + lc - 16, "ENDSOURCETABLE\r\n") == 0);
	VERIFIE_ENTIERS(reponse_sourcetable_tete(FORME_NTRIP1, date, lc, tete, 20), 0); // tampon trop petit
	free(corps);
	free(t);
	sourcetable_liberer(&st);
	// Fichier vide : ENDSOURCETABLE seul, Content-Length: 16 (p17).
	VERIFIE(sourcetable_lire_texte("", 0, &st, &err));
	t = sourcetable_entiere(&st, aucune, FORME_HTTP, &n);
	VERIFIE(strstr(t, "Content-Length: 16\r\n") != nullptr);
	VERIFIE(n > 20 && strcmp(t + n - 20, "\r\n\r\nENDSOURCETABLE\r\n") == 0);
	free(t);
	sourcetable_liberer(&st);
}

static void essai_echappement_journal(void)
{
	char t[64];
	journal_echapper("/BASE1", 6, t, sizeof t);
	VERIFIE_CHAINES(t, "/BASE1");
	static const char forge[] = "/x\r\n2026 faux\x1b[1m\\\"\x7f\xc3\xa9";
	journal_echapper(forge, sizeof forge - 1, t, sizeof t);
	VERIFIE_CHAINES(t, "/x\\x0d\\x0a2026 faux\\x1b[1m\\x5c\\x22\\x7f\xc3\xa9");
	journal_echapper("abcdef", 6, t, 4); // tronqué
	VERIFIE_CHAINES(t, "abc");
	journal_echapper("\r\r", 2, t, 6); // un échappement entier seulement
	VERIFIE_CHAINES(t, "\\x0d");
	// Commandes C1 (un terminal peut les exécuter : 0x9B est « CSI », comme ESC [) : échappées,
	// seules (octet brut) comme en UTF-8 (C2 80 à C2 9F). Relecture du 02/12/2026.
	static const char c1[] = "a\x9b" "31m\xc2\x9b" "32m\xc2\x80\xc2\x9f";
	journal_echapper(c1, sizeof c1 - 1, t, sizeof t);
	VERIFIE_CHAINES(t, "a\\x9b31m\\xc2\\x9b32m\\xc2\\x80\\xc2\\x9f");
	// Octets de 0x80 ou plus hors d'un caractère UTF-8 valide : échappés un à un (octet de suite
	// seul, 0xFF, forme trop longue C0 AF et E0 80 AF, demi-codet ED A0 80, au-delà de U+10FFFF,
	// séquence coupée en fin de texte).
	static const char faux[] = "\x80\xff\xc0\xaf\xe0\x80\xaf\xed\xa0\x80\xf4\x90\x80\x80\xc3";
	char g[128];
	journal_echapper(faux, sizeof faux - 1, g, sizeof g);
	VERIFIE_CHAINES(g, "\\x80\\xff\\xc0\\xaf\\xe0\\x80\\xaf\\xed\\xa0\\x80\\xf4\\x90\\x80\\x80\\xc3");
	// Caractères UTF-8 valides (2, 3 et 4 octets, premier et dernier de chaque longueur) : tels quels.
	static const char bons[] = "\xc2\xa0\xc3\xa9\xdf\xbf\xe0\xa0\x80\xe2\x82\xac\xef\xbf\xbf\xf0\x90\x80\x80\xf4\x8f\xbf\xbf";
	journal_echapper(bons, sizeof bons - 1, g, sizeof g);
	VERIFIE_CHAINES(g, bons);
	// Séparateurs U+2028, U+2029 et contrôles bidirectionnels (U+061C, U+200E, U+200F, U+202A à
	// U+202E, U+2066 à U+2069) : échappés octet par octet (relecture de la PR 31). Un « RLO » (U+202E)
	// retourne la suite de la ligne à l'affichage. Leurs voisins (U+200D, U+2027, U+202F, U+2065,
	// U+206A) restent tels quels.
	static const char trompeurs[] = "\xe2\x80\xa8\xe2\x80\xa9\xe2\x80\xaa\xe2\x80\xae\xe2\x81\xa6\xe2\x81\xa9"
					"\xe2\x80\x8e\xe2\x80\x8f\xd8\x9c";
	journal_echapper(trompeurs, sizeof trompeurs - 1, g, sizeof g);
	VERIFIE_CHAINES(g, "\\xe2\\x80\\xa8\\xe2\\x80\\xa9\\xe2\\x80\\xaa\\xe2\\x80\\xae\\xe2\\x81\\xa6"
			   "\\xe2\\x81\\xa9\\xe2\\x80\\x8e\\xe2\\x80\\x8f\\xd8\\x9c");
	static const char voisins[] = "\xe2\x80\x8d\xe2\x80\xa7\xe2\x80\xaf\xe2\x81\xa5\xe2\x81\xaa";
	journal_echapper(voisins, sizeof voisins - 1, g, sizeof g);
	VERIFIE_CHAINES(g, voisins);
	// Jamais un caractère coupé par la taille du tampon : entier ou pas du tout.
	journal_echapper("ab\xc3\xa9", 4, t, 4);
	VERIFIE_CHAINES(t, "ab");
	journal_echapper("ab\xc3\xa9", 4, t, 5);
	VERIFIE_CHAINES(t, "ab\xc3\xa9");
	journal_echapper("\xe2\x82\xac", 3, t, 3);
	VERIFIE_CHAINES(t, "");
	// Tampon de sortie alloué à la taille exacte (ASan et valgrind voient un octet de trop).
	for (size_t taille = 1; taille <= 12; taille++) {
		char *exact = malloc(taille);
		VERIFIE(exact != nullptr);
		if (exact != nullptr) {
			journal_echapper("\x9b\xc3\xa9\r\xf0\x9f\x98\x80z", 9, exact, taille);
			VERIFIE(strlen(exact) < taille);
			free(exact);
		}
	}
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_date_et_forme);
	ESSAI(essai_erreurs);
	ESSAI(essai_refus_rover);
	ESSAI(essai_flux);
	ESSAI(essai_sourcetable);
	ESSAI(essai_echappement_journal);
	return harnais_bilan();
}
