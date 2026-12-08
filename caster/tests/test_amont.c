// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du relais amont, fonctions pures (src/amont/amont.c, docs/extensions/relais-amont.md) :
// fichier d'identifiants (forme, droits, lien, taille ; messages sans le secret), requête NTRIP 1
// et 2 à l'octet près (Authorization, jeton, hôte IPv6, champs refusés, place qui manque : sortie
// effacée), phrase GGA (somme de contrôle, hémisphères, arrondi des minutes, bornes), attente
// croissante plafonnée, lecture de la réponse (200 et chunked, ICY seul, ICY suivi d'une ligne
// vide ou d'en-têtes, refus 401 et 404, sourcetable rendue, illisible, bornes, octet par octet).

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "amont/amont.h"
#include "harnais.h"

static const char JETON[] = "00112233445566778899aabbccddeeff";

static void essai_identifiants_texte(void)
{
	struct amont_identifiants id;
	struct erreur err;
	VERIFIE(amont_identifiants_lire_texte("relais:mdp-essai:avec:deux-points\n", 34, &id, &err));
	VERIFIE_CHAINES(id.utilisateur, "relais");
	VERIFIE_CHAINES(id.mdp, "mdp-essai:avec:deux-points");
	amont_identifiants_liberer(&id);
	VERIFIE(id.utilisateur == nullptr && id.mdp == nullptr);
	// Fin de ligne CRLF, ou aucune ; mot de passe vide admis.
	VERIFIE(amont_identifiants_lire_texte("u:p\r\n", 5, &id, &err));
	VERIFIE_CHAINES(id.mdp, "p");
	amont_identifiants_liberer(&id);
	VERIFIE(amont_identifiants_lire_texte("u:", 2, &id, &err));
	VERIFIE_CHAINES(id.mdp, "");
	amont_identifiants_liberer(&id);
	// Refus : sans « : », utilisateur vide, deux lignes, contrôle, vide. Le message ne cite rien.
	const char *mauvais[] = {"mdp-secret-sans-deux-points", ":mdp-secret-x", "u:mdp-secret-x\nautre:ligne",
				 "u:mdp\tsecret-x", "", "\n"};
	for (size_t k = 0; k < sizeof mauvais / sizeof mauvais[0]; k++) {
		VERIFIE(!amont_identifiants_lire_texte(mauvais[k], strlen(mauvais[k]), &id, &err));
		VERIFIE(id.utilisateur == nullptr && id.mdp == nullptr);
		VERIFIE(strstr(err.texte, "secret") == nullptr);
	}
	struct amont_identifiants a = {};
	struct amont_identifiants b = {};
	VERIFIE(amont_identifiants_egaux(&a, &b));
	VERIFIE(amont_identifiants_lire_texte("u:p", 3, &a, &err));
	VERIFIE(!amont_identifiants_egaux(&a, &b));
	VERIFIE(amont_identifiants_lire_texte("u:q", 3, &b, &err));
	VERIFIE(!amont_identifiants_egaux(&a, &b));
	amont_identifiants_liberer(&b);
	VERIFIE(amont_identifiants_lire_texte("u:p", 3, &b, &err));
	VERIFIE(amont_identifiants_egaux(&a, &b));
	amont_identifiants_liberer(&a);
	amont_identifiants_liberer(&b);
}

static void ecrire(const char *chemin, const char *texte, mode_t mode)
{
	(void)unlink(chemin);
	int fd = open(chemin, O_WRONLY | O_CREAT | O_EXCL, 0600);
	VERIFIE(fd >= 0);
	if (fd < 0) {
		return;
	}
	VERIFIE(write(fd, texte, strlen(texte)) == (ssize_t)strlen(texte));
	VERIFIE(fchmod(fd, mode) == 0);
	(void)close(fd);
}

static void essai_identifiants_fichier(void)
{
	char d[] = "/tmp/essai-amont-XXXXXX";
	VERIFIE(mkdtemp(d) != nullptr);
	char f[64];
	char lien[64];
	(void)snprintf(f, sizeof f, "%s/id", d);
	(void)snprintf(lien, sizeof lien, "%s/lien", d);
	struct amont_identifiants id;
	struct erreur err;
	ecrire(f, "relais:mdp-secret-fichier\n", 0600);
	VERIFIE(amont_identifiants_lire(f, &id, &err));
	VERIFIE_CHAINES(id.mdp, "mdp-secret-fichier");
	amont_identifiants_liberer(&id);
	ecrire(f, "relais:mdp-secret-fichier\n", 0400);
	VERIFIE(amont_identifiants_lire(f, &id, &err));
	amont_identifiants_liberer(&id);
	// Lisible du groupe ou des autres : refusé.
	ecrire(f, "relais:mdp-secret-fichier\n", 0640);
	VERIFIE(!amont_identifiants_lire(f, &id, &err));
	VERIFIE(strstr(err.texte, "0600") != nullptr);
	ecrire(f, "relais:mdp-secret-fichier\n", 0604);
	VERIFIE(!amont_identifiants_lire(f, &id, &err));
	// Seulement 0600 ou 0400 (docs/extensions/relais-amont.md § 2) : exécutable, 0200, bits
	// spéciaux refusés aussi.
	static const mode_t refuses[] = {0700, 0500, 0200, 0000, 0300, 04600, 02600, 01600, 0100};
	for (size_t k = 0; k < sizeof refuses / sizeof refuses[0]; k++) {
		ecrire(f, "relais:mdp-secret-fichier\n", refuses[k]);
		VERIFIE(!amont_identifiants_lire(f, &id, &err));
		// Sans droit de lecture du propriétaire, un utilisateur autre que root est arrêté dès
		// l'ouverture (EACCES, la CI) ; root ouvre et le contrôle du mode refuse.
		if ((refuses[k] & 0400) != 0 || geteuid() == 0) {
			VERIFIE(strstr(err.texte, "0600 ou 0400") != nullptr);
		} else {
			VERIFIE(strstr(err.texte, "ouverture impossible") != nullptr);
			VERIFIE(strstr(err.texte, strerror(EACCES)) != nullptr);
		}
		VERIFIE(strstr(err.texte, "mdp-secret") == nullptr);
	}
	// Lien symbolique : refusé (O_NOFOLLOW), même vers un bon fichier.
	ecrire(f, "relais:mdp-secret-fichier\n", 0600);
	VERIFIE(symlink(f, lien) == 0);
	VERIFIE(!amont_identifiants_lire(lien, &id, &err));
	(void)unlink(lien);
	// Dossier, absent : refusés.
	VERIFIE(!amont_identifiants_lire(d, &id, &err));
	(void)snprintf(lien, sizeof lien, "%s/absent", d);
	VERIFIE(!amont_identifiants_lire(lien, &id, &err));
	// Trop gros (AMONT_IDENTIFIANTS_MAX + 1 octets) : refusé ; à la borne : lu.
	char gros[AMONT_IDENTIFIANTS_MAX + 2];
	memset(gros, 'x', sizeof gros);
	gros[0] = 'u';
	gros[1] = ':';
	gros[AMONT_IDENTIFIANTS_MAX] = '\0';
	ecrire(f, gros, 0600);
	VERIFIE(amont_identifiants_lire(f, &id, &err));
	VERIFIE_ENTIERS(strlen(id.mdp), AMONT_IDENTIFIANTS_MAX - 2);
	amont_identifiants_liberer(&id);
	gros[AMONT_IDENTIFIANTS_MAX] = 'x';
	gros[AMONT_IDENTIFIANTS_MAX + 1] = '\0';
	ecrire(f, gros, 0600);
	VERIFIE(!amont_identifiants_lire(f, &id, &err));
	VERIFIE(strstr(err.texte, "trop gros") != nullptr);
	ecrire(f, "mdp-secret-sans-deux-points\n", 0600);
	VERIFIE(!amont_identifiants_lire(f, &id, &err));
	VERIFIE(strstr(err.texte, "secret") == nullptr);
	(void)unlink(f);
	(void)rmdir(d);
}

[[nodiscard]] static bool contient(const char *p, size_t n, const char *mot)
{
	size_t l = strlen(mot);
	for (size_t k = 0; k + l <= n; k++) {
		if (memcmp(p + k, mot, l) == 0) {
			return true;
		}
	}
	return false;
}

static void essai_requete(void)
{
	struct amont_identifiants id;
	struct erreur err;
	VERIFIE(amont_identifiants_lire_texte("relais:mdp-essai", 16, &id, &err));
	char q[AMONT_REQUETE_MAX];
	struct amont_demande d = {.hote = "amont.essai", .port = 2101, .montage = "BASE1", .version = 2, .id = &id,
				  .jeton = JETON};
	size_t n = amont_requete(&d, q, sizeof q);
	// base64("relais:mdp-essai") = cmVsYWlzOm1kcC1lc3NhaQ==
	const char *attendu2 = "GET /BASE1 HTTP/1.1\r\n"
			       "Host: amont.essai:2101\r\n"
			       "User-Agent: NTRIP RTK Community Client 0.8.1\r\n"
			       "Ntrip-Version: Ntrip/2.0\r\n"
			       "Connection: close\r\n"
			       "X-Caster-Relais: 00112233445566778899aabbccddeeff\r\n"
			       "Authorization: Basic cmVsYWlzOm1kcC1lc3NhaQ==\r\n"
			       "\r\n";
	VERIFIE_ENTIERS(n, strlen(attendu2));
	VERIFIE_CHAINES(q, attendu2);
	d.version = 1;
	d.id = nullptr;
	d.jeton = nullptr;
	d.hote = "::1";
	d.port = 2102;
	n = amont_requete(&d, q, sizeof q);
	const char *attendu1 = "GET /BASE1 HTTP/1.0\r\n"
			       "Host: [::1]:2102\r\n"
			       "User-Agent: NTRIP RTK Community Client 0.8.1\r\n"
			       "\r\n";
	VERIFIE_ENTIERS(n, strlen(attendu1));
	VERIFIE_CHAINES(q, attendu1);
	// Identifiants vides (aucun fichier) : pas d'Authorization.
	struct amont_identifiants vide = {};
	d.id = &vide;
	VERIFIE(amont_requete(&d, q, sizeof q) == strlen(attendu1));
	// Champs refusés : rien qui puisse couper la requête.
	d.id = &id;
	d.version = 2;
	d.hote = "amont.essai\r\nX: y";
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	d.hote = "amont essai";
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	d.hote = "amont.essai";
	d.montage = "BASE1 HTTP/1.0";
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	d.montage = "";
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	d.montage = "BASE1";
	d.version = 3;
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	d.version = 2;
	d.jeton = "pas-un-jeton\r\n";
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	d.jeton = JETON;
	char u_deux[] = "a:b";
	char m_deux[] = "c";
	char u_ctl[] = "a";
	char m_ctl[] = "c\r\nX: y";
	struct amont_identifiants deux = {.utilisateur = u_deux, .mdp = m_deux};
	d.id = &deux;
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	struct amont_identifiants ctl = {.utilisateur = u_ctl, .mdp = m_ctl};
	d.id = &ctl;
	VERIFIE(amont_requete(&d, q, sizeof q) == 0);
	// Place qui manque (à chaque longueur) : 0, et la sortie ne garde rien de l'Authorization.
	d.id = &id;
	size_t complet = amont_requete(&d, q, sizeof q);
	VERIFIE(complet > 0);
	for (size_t t = 1; t <= complet; t++) {
		char p[AMONT_REQUETE_MAX];
		memset(p, 'Z', sizeof p);
		VERIFIE(amont_requete(&d, p, t) == 0);
		VERIFIE(!contient(p, t, "cmVsYWlz"));
	}
	VERIFIE(amont_requete(&d, q, complet + 1) == complet);
	amont_identifiants_liberer(&id);
}

[[nodiscard]] static unsigned int somme(const char *g)
{
	unsigned int s = 0;
	for (const char *p = g + 1; *p != '*'; p++) {
		s ^= (unsigned char)*p;
	}
	return s;
}

static void essai_gga(void)
{
	char g[AMONT_GGA_MAX];
	size_t n = amont_gga(48.85, 2.35, 35.0, 0, g, sizeof g);
	static const char p1[] = "$GPGGA,000000.00,4851.00000,N,00221.00000,E,1,12,1.0,35.0,M,0.0,M,,*";
	size_t l1 = sizeof p1 - 1;
	VERIFIE(n == l1 + 4 && n == strlen(g));
	VERIFIE(strncmp(g, p1, l1) == 0);
	char hex[3] = {g[l1], g[l1 + 1], '\0'};
	char *fin = nullptr;
	unsigned int cs = (unsigned int)strtoul(hex, &fin, 16);
	VERIFIE(fin == hex + 2);
	VERIFIE_ENTIERS(cs, somme(g));
	VERIFIE_ENTIERS(cs, 0x61); // calculée à la main sur p1
	VERIFIE_CHAINES(g + l1 + 2, "\r\n");
	// Sud, ouest, heure.
	n = amont_gga(-33.5, -70.25, -12.0, 3600 * 13 + 60 * 7 + 9, g, sizeof g);
	static const char p2[] = "$GPGGA,130709.00,3330.00000,S,07015.00000,W,1,12,1.0,-12.0,M,0.0,M,,*";
	VERIFIE(n == sizeof p2 - 1 + 4);
	VERIFIE(strncmp(g, p2, sizeof p2 - 1) == 0);
	// Arrondi : jamais « 60.00000 » minutes.
	n = amont_gga(45.9999999999, 0.0, 0.0, 0, g, sizeof g);
	VERIFIE(n > 0 && strstr(g, ",4600.00000,N,") != nullptr);
	// Bornes, place.
	VERIFIE(amont_gga(90.0, 180.0, 0.0, 0, g, sizeof g) > 0);
	VERIFIE(amont_gga(90.1, 0.0, 0.0, 0, g, sizeof g) == 0);
	VERIFIE(amont_gga(0.0, -180.1, 0.0, 0, g, sizeof g) == 0);
	VERIFIE(amont_gga(0.0, 0.0, 1e9, 0, g, sizeof g) == 0);
	VERIFIE(amont_gga(nan(""), 0.0, 0.0, 0, g, sizeof g) == 0);
	VERIFIE(amont_gga(0.0, 0.0, 0.0, 0, g, 20) == 0);
}

static void essai_attente(void)
{
	VERIFIE_ENTIERS(amont_attente_s(1, 2, 120), 2);
	VERIFIE_ENTIERS(amont_attente_s(2, 2, 120), 4);
	VERIFIE_ENTIERS(amont_attente_s(3, 2, 120), 8);
	VERIFIE_ENTIERS(amont_attente_s(7, 2, 120), 120);
	VERIFIE_ENTIERS(amont_attente_s(64, 2, 120), 120);
	VERIFIE_ENTIERS(amont_attente_s(0, 2, 120), 2);
	VERIFIE_ENTIERS(amont_attente_s(64, 86400, 86400), 86400);
	VERIFIE_ENTIERS(amont_attente_s(64, 1, INT64_MAX), INT64_MAX);
	VERIFIE_ENTIERS(amont_attente_s(3, 0, 0), 1);
}

// Lit tout `t` d'un coup ; rend le résultat et les octets pris.
[[nodiscard]] static enum amont_lecture lire(const char *t, struct amont_reponse *r, size_t *pris)
{
	amont_reponse_init(r);
	return amont_reponse_avancer(r, (const unsigned char *)t, strlen(t), pris);
}

// Octet par octet : même résultat et même nombre d'octets pris.
[[nodiscard]] static enum amont_lecture lire_un_a_un(const char *t, struct amont_reponse *r, size_t *pris)
{
	amont_reponse_init(r);
	*pris = 0;
	enum amont_lecture l = AMONT_ATTENTE;
	for (size_t k = 0; t[k] != '\0' && l == AMONT_ATTENTE; k++) {
		size_t p;
		l = amont_reponse_avancer(r, (const unsigned char *)t + k, 1, &p);
		*pris += p;
	}
	return l;
}

static void verifier_lecture(const char *t, enum amont_lecture attendue, size_t pris_attendu)
{
	struct amont_reponse r;
	size_t pris;
	VERIFIE_ENTIERS(lire(t, &r, &pris), attendue);
	VERIFIE_ENTIERS(pris, pris_attendu);
	VERIFIE_ENTIERS(lire_un_a_un(t, &r, &pris), attendue);
	VERIFIE_ENTIERS(pris, pris_attendu);
}

static void essai_reponse(void)
{
	struct amont_reponse r;
	size_t pris;
	const char *h2 = "HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\nTransfer-Encoding: chunked\r\n\r\n";
	char t[256];
	(void)snprintf(t, sizeof t, "%s\xd3", h2);
	VERIFIE_ENTIERS(lire(t, &r, &pris), AMONT_FLUX);
	VERIFIE_ENTIERS(pris, strlen(h2));
	VERIFIE(r.chunked && !r.icy && r.code == 200);
	verifier_lecture(t, AMONT_FLUX, strlen(h2));
	// ICY seul, suivi du flux tout de suite : rien du flux n'est pris.
	verifier_lecture("ICY 200 OK\r\n\xd3\x00", AMONT_FLUX, 12);
	VERIFIE_ENTIERS(lire("ICY 200 OK\r\n\xd3\x00", &r, &pris), AMONT_FLUX);
	VERIFIE(r.icy && !r.chunked);
	// ICY suivi d'une ligne vide (forme de ce caster et de l'actuel), ou d'en-têtes.
	verifier_lecture("ICY 200 OK\r\n\r\n\xd3", AMONT_FLUX, 14);
	verifier_lecture("ICY 200 OK\r\nServer: essai\r\nTransfer-Encoding: chunked\r\n\r\n\xd3", AMONT_FLUX, 57);
	VERIFIE_ENTIERS(lire("ICY 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n", &r, &pris), AMONT_FLUX);
	VERIFIE(!r.chunked); // jamais de chunked en NTRIP 1
	// ICY suivi tout de suite d'un flux RTCM 2 (0x66 « f », octets 0x40 à 0x7F, aucune fin de
	// ligne) : c'est le flux, pas un en-tête ; les octets lus pour le savoir en sont le début.
	static const char rtcm2[] = "ICY 200 OK\r\nfYZab@[q`Q\x7f}Lm";
	VERIFIE_ENTIERS(lire(rtcm2, &r, &pris), AMONT_FLUX);
	VERIFIE_ENTIERS(r.prefixe, 5); // « fYZab », puis « @ » (ni lettre ni « : ») : non pris
	VERIFIE_ENTIERS(pris, 12 + 5);
	VERIFIE(memcmp(r.ligne, "fYZab", 5) == 0);
	verifier_lecture(rtcm2, AMONT_FLUX, 17);
	VERIFIE_ENTIERS(r.prefixe, 5);
	// Que des lettres : au-delà de AMONT_NOM_ICY_MAX sans « : », c'est le flux.
	static char lettres[12 + AMONT_NOM_ICY_MAX + 8];
	memcpy(lettres, "ICY 200 OK\r\n", 12);
	memset(lettres + 12, 'f', AMONT_NOM_ICY_MAX + 4);
	lettres[sizeof lettres - 1] = '\0';
	VERIFIE_ENTIERS(lire(lettres, &r, &pris), AMONT_FLUX);
	VERIFIE_ENTIERS(r.prefixe, AMONT_NOM_ICY_MAX);
	VERIFIE_ENTIERS(pris, 12 + AMONT_NOM_ICY_MAX);
	lettres[12 + AMONT_NOM_ICY_MAX] = '\0'; // pas encore décidé : attente, tout est pris
	VERIFIE_ENTIERS(lire(lettres, &r, &pris), AMONT_ATTENTE);
	VERIFIE_ENTIERS(pris, 12 + AMONT_NOM_ICY_MAX);
	// Un en-tête (« Nom: ») est lu comme tel ; « 1x: » n'en est pas un (nom commencé par un chiffre).
	verifier_lecture("ICY 200 OK\r\nX-Nom-2: v\r\n\r\n\xd3", AMONT_FLUX, 26);
	VERIFIE_ENTIERS(r.prefixe, 0);
	verifier_lecture("ICY 200 OK\r\n1x: v", AMONT_FLUX, 12);
	// ICY sans rien après : attente.
	VERIFIE_ENTIERS(lire("ICY 200 OK\r\n", &r, &pris), AMONT_ATTENTE);
	// Refus.
	VERIFIE_ENTIERS(lire("HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic\r\n\r\n", &r, &pris), AMONT_REFUS);
	VERIFIE_ENTIERS(r.code, 401);
	VERIFIE_ENTIERS(lire("HTTP/1.0 404 Not Found\r\n", &r, &pris), AMONT_REFUS);
	VERIFIE_ENTIERS(r.code, 404);
	VERIFIE_ENTIERS(lire("ICY 401 Unauthorized\r\n", &r, &pris), AMONT_REFUS);
	// Sourcetable rendue : point de montage inconnu de l'amont (NTRIP 1 et 2).
	VERIFIE_ENTIERS(lire("SOURCETABLE 200 OK\r\nServer: x\r\n", &r, &pris), AMONT_TABLE);
	verifier_lecture("HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\n\r\nSTR;", AMONT_TABLE, 51);
	// Illisibles.
	VERIFIE_ENTIERS(lire("BONJOUR\r\n", &r, &pris), AMONT_ILLISIBLE);
	VERIFIE_ENTIERS(lire("HTTP/1.1 2000 OK\r\n", &r, &pris), AMONT_ILLISIBLE);
	VERIFIE_ENTIERS(lire("HTTP/1.1 099 OK\r\n", &r, &pris), AMONT_ILLISIBLE);
	VERIFIE_ENTIERS(lire("HTTP/1.1 20x OK\r\n", &r, &pris), AMONT_ILLISIBLE);
	// Bornes : ligne de AMONT_LIGNE_MAX octets acceptée, une de plus refusée ; trop d'en-têtes.
	static char longue[AMONT_LIGNE_MAX + 64];
	memset(longue, 'a', sizeof longue);
	memcpy(longue, "HTTP/1.1 200 OK\r\nX: ", 20);
	memcpy(longue + 17 + AMONT_LIGNE_MAX - 1, "\r\n", 3);
	VERIFIE_ENTIERS(lire(longue, &r, &pris), AMONT_ATTENTE); // la ligne de 1 024 octets (CR compris) tient
	memcpy(longue + 17 + AMONT_LIGNE_MAX - 1, "a\r\n", 4);
	VERIFIE_ENTIERS(lire(longue, &r, &pris), AMONT_ILLISIBLE);
	static char beaucoup[16 * (AMONT_LIGNES_MAX + 2) + 64];
	size_t l = (size_t)snprintf(beaucoup, sizeof beaucoup, "HTTP/1.1 200 OK\r\n");
	for (int k = 0; k <= AMONT_LIGNES_MAX; k++) {
		l += (size_t)snprintf(beaucoup + l, sizeof beaucoup - l, "X-%d: y\r\n", k);
	}
	VERIFIE_ENTIERS(lire(beaucoup, &r, &pris), AMONT_ILLISIBLE);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_identifiants_texte);
	ESSAI(essai_identifiants_fichier);
	ESSAI(essai_requete);
	ESSAI(essai_gga);
	ESSAI(essai_attente);
	ESSAI(essai_reponse);
	return harnais_bilan();
}
