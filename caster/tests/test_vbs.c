// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'aiguillage VBS (src/near/vbs.c, contrat ntrip.md § 6) : fenêtre et sortie de la
// fenêtre, chemin et requête du banc 10 à l'octet près, hôte refusé, lecture de la réponse du
// caster VBS (200 et flux, 404 au statut seul, ICY, chunked, illisible, bornes, octet par octet).

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "commun/gga.h"
#include "harnais.h"
#include "near/vbs.h"

static void essai_fenetre(void)
{
	// Banc 10 : fenêtre 13-60 km ; 26,7 et 37,8 km dedans, 1,36 km dehors.
	VERIFIE(vbs_dans_fenetre(26686.96f, 13, 60));
	VERIFIE(vbs_dans_fenetre(37806.29f, 13, 60));
	VERIFIE(!vbs_dans_fenetre(1355.96f, 13, 60));
	VERIFIE(!vbs_dans_fenetre(60001.0f, 13, 60));
	// Bornes comprises.
	VERIFIE(vbs_dans_fenetre(13000.0f, 13, 60));
	VERIFIE(vbs_dans_fenetre(60000.0f, 13, 60));
	// Sortie : seulement au-delà de la fenêtre élargie de l'hystérésis.
	VERIFIE(!vbs_hors_fenetre(12600.0f, 13, 60, 500));
	VERIFIE(vbs_hors_fenetre(12499.0f, 13, 60, 500));
	VERIFIE(!vbs_hors_fenetre(60400.0f, 13, 60, 500));
	VERIFIE(vbs_hors_fenetre(60501.0f, 13, 60, 500));
	VERIFIE(vbs_hors_fenetre(NAN, 13, 60, 500));
}

static void essai_chemin_et_requete(void)
{
	const char *t = "$GPGGA,120000.00,4600.0000000,N,00450.4000000,E,4,12,0.90,100.000,M,47.000,M,,*55";
	struct gga g = {0};
	struct near_position p = {0.0f, 0.0f};
	VERIFIE(gga_lire(t, strlen(t), &g) && near_position_gga(&g, &p));
	char chemin[VBS_CHEMIN_MAX];
	VERIFIE(vbs_chemin(p, &g, 3, 1, chemin, sizeof chemin));
	VERIFIE_CHAINES(chemin, "/46.000000/4.840000/147.0?c=3.1");
	char r[VBS_REQUETE_MAX];
	size_t n = vbs_requete(chemin, "127.0.0.1", 24103, r, sizeof r);
	VERIFIE_CHAINES(r, "GET /46.000000/4.840000/147.0?c=3.1 HTTP/1.1\r\n"
			   "Host: 127.0.0.1:24103\r\n"
			   "User-Agent: NTRIP RTK Community Client 0.8.1\r\n"
			   "Content-Length: 0\r\n"
			   "Connection: close\r\n"
			   "Ntrip-Version: Ntrip/2.0\r\n"
			   "\r\n");
	VERIFIE_ENTIERS(n, 181); // 177 octets avant le nouveau nom de l'agent NTRIP dans la copie publiée (+4)
	// Banc 10 r3 : 46,1° (simple précision : 46.099998).
	t = "$GPGGA,120000.00,4606.0000000,N,00450.4000000,E,4,12,0.90,100.000,M,47.000,M,,*53";
	VERIFIE(gga_lire(t, strlen(t), &g) && near_position_gga(&g, &p));
	VERIFIE(vbs_chemin(p, &g, 6, 1, chemin, sizeof chemin));
	VERIFIE_CHAINES(chemin, "/46.099998/4.840000/147.0?c=6.1");
	// Sud, ouest, sans altitude : 0.0 ; altitude démesurée : bornée.
	struct gga sans = {.qualite = 1};
	VERIFIE(vbs_chemin((struct near_position){-33.85f, -70.75f}, &sans, 12, 7, chemin, sizeof chemin));
	VERIFIE_CHAINES(chemin, "/-33.849998/-70.750000/0.0?c=12.7");
	struct gga haute = {.qualite = 1, .altitude_lue = true, .altitude = 1e300, .ondulation = 1e300};
	VERIFIE(vbs_chemin((struct near_position){90.0f, -180.0f}, &haute, UINT64_MAX, 4294967295U, chemin,
			   sizeof chemin));
	VERIFIE_CHAINES(chemin, "/90.000000/-180.000000/99999999.0?c=18446744073709551615.4294967295");
	VERIFIE(!vbs_chemin(p, &g, 6, 1, chemin, 10));
	// Hôte : rien qui puisse couper la requête ; IPv6 entre crochets ; place insuffisante.
	VERIFIE(vbs_requete("/1/2/3.0?c=1.1", "vbs.exemple.invalid\r\nX: y", 2101, r, sizeof r) == 0);
	VERIFIE(vbs_requete("/1/2/3.0?c=1.1", "a b", 2101, r, sizeof r) == 0);
	VERIFIE(vbs_requete("/1/2/3.0?c=1.1", "", 2101, r, sizeof r) == 0);
	VERIFIE(vbs_requete("/1/2/3.0?c=1.1", "::1", 2101, r, sizeof r) > 0);
	VERIFIE(strstr(r, "\r\nHost: [::1]:2101\r\n") != nullptr);
	VERIFIE(vbs_requete("/1/2/3.0?c=1.1", "vbs.exemple.invalid", 2101, r, 40) == 0);
}

// Lit `texte` d'un coup, puis octet par octet : même résultat, même nombre d'octets pris.
[[nodiscard]] static enum vbs_lecture lire(const char *texte, size_t *pris, struct vbs_reponse *r)
{
	size_t n = strlen(texte);
	vbs_reponse_init(r);
	enum vbs_lecture l = vbs_reponse_avancer(r, (const unsigned char *)texte, n, pris);
	struct vbs_reponse r2;
	vbs_reponse_init(&r2);
	enum vbs_lecture l2 = VBS_ATTENTE;
	size_t total = 0;
	for (size_t k = 0; k < n && l2 == VBS_ATTENTE; k++) {
		size_t p;
		l2 = vbs_reponse_avancer(&r2, (const unsigned char *)texte + k, 1, &p);
		total += p;
	}
	VERIFIE(l2 == l && total == *pris && r2.code == r->code && r2.chunked == r->chunked);
	return l;
}

static void essai_reponse(void)
{
	struct vbs_reponse r;
	size_t pris;
	// Banc 10 u1 : 200, puis le flux juste après la ligne vide (45 octets d'en-têtes).
	VERIFIE(lire("HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n\xd3\x00\x15", &pris, &r) == VBS_FLUX);
	VERIFIE(pris == 45 && r.code == 200 && !r.chunked);
	// Banc 10 u2 : 404 rendu au statut lu (24 octets pris, 40 laissés : « left 40 »).
	VERIFIE(lire("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", &pris, &r) ==
		VBS_REFUS);
	VERIFIE(pris == 24 && r.code == 404);
	VERIFIE(lire("ICY 200 OK\r\n\r\n", &pris, &r) == VBS_FLUX && pris == 14);
	// ICY avec RTCM 3 immédiatement après le statut : garder le premier octet.
	VERIFIE(lire("ICY 200 OK\r\n\xd3", &pris, &r) == VBS_FLUX && pris == 12 && !r.chunked);
	VERIFIE(lire("ICY 200 OK\r\nServer: test\r\n\r\n\xd3", &pris, &r) == VBS_FLUX && pris == 28);
	VERIFIE(lire("HTTP/1.1 200 OK\r\n\xd3", &pris, &r) == VBS_ATTENTE);
	VERIFIE(lire("HTTP/1.0 503 Service Unavailable\n", &pris, &r) == VBS_REFUS && r.code == 503);
	VERIFIE(lire("HTTP/1.1 401\r\n", &pris, &r) == VBS_REFUS && r.code == 401);
	VERIFIE(lire("HTTP/1.1 200 OK\r\ntransfer-ENCODING: gzip, Chunked\r\n\r\n", &pris, &r) == VBS_FLUX &&
		r.chunked);
	VERIFIE(lire("HTTP/1.1 200 OK\r\nX-Transfer-Encoding: chunked\r\n\r\n", &pris, &r) == VBS_FLUX && !r.chunked);
	// Attente : statut ou en-têtes pas finis.
	VERIFIE(lire("HTTP/1.1 200 OK\r\nServer: x", &pris, &r) == VBS_ATTENTE);
	VERIFIE(lire("", &pris, &r) == VBS_ATTENTE && pris == 0);
	// Illisibles.
	const char *faux[] = {"SOURCETABLE 200 OK\r\n", "HTTP/2 200\r\n",   "HTTP/1.1 2000 OK\r\n",
			      "HTTP/1.1 20 OK\r\n",     "HTTP/1.1 abc\r\n", "\r\n",
			      "HTTP/1.1 099 x\r\n",     "ICY200 OK\r\n"};
	for (size_t k = 0; k < sizeof faux / sizeof faux[0]; k++) {
		VERIFIE(lire(faux[k], &pris, &r) == VBS_ILLISIBLE);
	}
	// Bornes : ligne de plus de 1 024 octets ; plus de 100 en-têtes ; plus de 16 Kio d'en-têtes.
	static char t[40000];
	size_t n = (size_t)snprintf(t, sizeof t, "HTTP/1.1 200 OK\r\nX: ");
	memset(t + n, 'a', 1100);
	t[n + 1100] = '\0';
	VERIFIE(lire(t, &pris, &r) == VBS_ILLISIBLE);
	n = (size_t)snprintf(t, sizeof t, "HTTP/1.1 200 OK\r\n");
	for (int k = 0; k < 101; k++) {
		n += (size_t)snprintf(t + n, sizeof t - n, "X: y\r\n");
	}
	(void)snprintf(t + n, sizeof t - n, "\r\n");
	VERIFIE(lire(t, &pris, &r) == VBS_ILLISIBLE);
	n = (size_t)snprintf(t, sizeof t, "HTTP/1.1 200 OK\r\n");
	for (int k = 0; k < 20; k++) {
		memset(t + n, 'b', 900);
		n += 900;
		n += (size_t)snprintf(t + n, sizeof t - n, "\r\n");
	}
	VERIFIE(lire(t, &pris, &r) == VBS_ILLISIBLE);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_fenetre);
	ESSAI(essai_chemin_et_requete);
	ESSAI(essai_reponse);
	return harnais_bilan();
}
