/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de l'analyse des adresses de mise à jour (src/maj_adresse.c, propre au hub C ; mission
 * 31, étape 1). La liste des cas a été écrite AVANT le code : formes acceptées avec leur forme
 * unique, formes refusées avec leur code, effet des deux options, tampon non terminé par un zéro,
 * sortie remise à zéro après un refus, forme unique stable quand on l'analyse à nouveau, phrases
 * de refus sans rien de l'adresse. Toutes les adresses sont factices (noms en .example, RFC 2606).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "maj_adresse.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

#define BL MH_MAJ_ADR_BOUCLE_LOCALE
#define RP MH_MAJ_ADR_RESEAU_PRIVE

struct cas {
	const char *entree;
	unsigned options;
	enum mh_maj_adr_code code;
	const char *norme; /* si accepté */
	const char *hote;
	unsigned port;
	const char *chemin;
};

static const struct cas CAS[] = {
	/* ---- acceptées ---- */
	{"https://depot.example", 0, MH_MAJ_ADR_OK, "https://depot.example/", "depot.example", 443, "/"},
	{"https://depot.example/", 0, MH_MAJ_ADR_OK, "https://depot.example/", "depot.example", 443, "/"},
	{"HTTPS://Depot.EXAMPLE/Projet/Station", 0, MH_MAJ_ADR_OK, "https://depot.example/Projet/Station/", "depot.example", 443, "/Projet/Station/"},
	{"https://depot.example:443/a", 0, MH_MAJ_ADR_OK, "https://depot.example/a/", "depot.example", 443, "/a/"},
	{"https://depot.example:8443/a/", 0, MH_MAJ_ADR_OK, "https://depot.example:8443/a/", "depot.example", 8443, "/a/"},
	{"https://depot.example:1", 0, MH_MAJ_ADR_OK, "https://depot.example:1/", "depot.example", 1, "/"},
	{"https://depot.example:65535", 0, MH_MAJ_ADR_OK, "https://depot.example:65535/", "depot.example", 65535, "/"},
	{"https://a-b.c-d.example/x_y/z~1/v1.2.3", 0, MH_MAJ_ADR_OK, "https://a-b.c-d.example/x_y/z~1/v1.2.3/", "a-b.c-d.example", 443, "/x_y/z~1/v1.2.3/"},
	{"https://xn--dpt-bma.example/", 0, MH_MAJ_ADR_OK, "https://xn--dpt-bma.example/", "xn--dpt-bma.example", 443, "/"},
	{"https://1a.2b.example/", 0, MH_MAJ_ADR_OK, "https://1a.2b.example/", "1a.2b.example", 443, "/"},
	{"https://depot.example/...", 0, MH_MAJ_ADR_OK, "https://depot.example/.../", "depot.example", 443, "/.../"},
	{"https://198.51.100.7/maj", 0, MH_MAJ_ADR_OK, "https://198.51.100.7/maj/", "198.51.100.7", 443, "/maj/"},
	{"https://[2001:DB8:0:0:0:0:0:1]/maj", 0, MH_MAJ_ADR_OK, "https://[2001:db8::1]/maj/", "2001:db8::1", 443, "/maj/"},
	{"https://[2001:db8::1]:8443", 0, MH_MAJ_ADR_OK, "https://[2001:db8::1]:8443/", "2001:db8::1", 8443, "/"},
	{"https://[2001:db8:0:1:0:0:0:1]/", 0, MH_MAJ_ADR_OK, "https://[2001:db8:0:1::1]/", "2001:db8:0:1::1", 443, "/"},
	{"https://[2001:db8:0:0:1:0:0:1]/", 0, MH_MAJ_ADR_OK, "https://[2001:db8::1:0:0:1]/", "2001:db8::1:0:0:1", 443, "/"},
	{"https://[2001:db8:1:2:3:4:5:6]/", 0, MH_MAJ_ADR_OK, "https://[2001:db8:1:2:3:4:5:6]/", "2001:db8:1:2:3:4:5:6", 443, "/"},
	{"https://[2001:db8:0:2:3:4:5:6]/", 0, MH_MAJ_ADR_OK, "https://[2001:db8:0:2:3:4:5:6]/", "2001:db8:0:2:3:4:5:6", 443, "/"},
	/* « :: » pour un seul groupe : lu, mais récrit « :0: » (trouvé par le fuzz : forme plus longue d'un octet) */
	{"https://[20b8:2001:db8::10:0:1:1]:8443", 0, MH_MAJ_ADR_OK, "https://[20b8:2001:db8:0:10:0:1:1]:8443/", "20b8:2001:db8:0:10:0:1:1", 8443, "/"},
	{"https://[2001:db8::]/", 0, MH_MAJ_ADR_OK, "https://[2001:db8::]/", "2001:db8::", 443, "/"},
	/* ---- options : boucle locale (essais) ---- */
	{"https://127.0.0.1:8443/maj", BL, MH_MAJ_ADR_OK, "https://127.0.0.1:8443/maj/", "127.0.0.1", 8443, "/maj/"},
	{"https://127.255.255.254/", BL, MH_MAJ_ADR_OK, "https://127.255.255.254/", "127.255.255.254", 443, "/"},
	{"https://[::1]:8443/", BL, MH_MAJ_ADR_OK, "https://[::1]:8443/", "::1", 8443, "/"},
	{"https://[0:0:0:0:0:0:0:1]/", BL, MH_MAJ_ADR_OK, "https://[::1]/", "::1", 443, "/"},
	{"https://127.0.0.1:8443/maj", 0, MH_MAJ_ADR_BOUCLE, nullptr, nullptr, 0, nullptr},
	{"https://127.0.0.1/", RP, MH_MAJ_ADR_BOUCLE, nullptr, nullptr, 0, nullptr},
	{"https://[::1]/", 0, MH_MAJ_ADR_BOUCLE, nullptr, nullptr, 0, nullptr},
	{"https://[::1]/", RP, MH_MAJ_ADR_BOUCLE, nullptr, nullptr, 0, nullptr},
	/* ---- options : réseau privé (miroir, serveur interne) ---- */
	{"https://10.1.2.3/maj", RP, MH_MAJ_ADR_OK, "https://10.1.2.3/maj/", "10.1.2.3", 443, "/maj/"},
	{"https://172.16.0.1/", RP, MH_MAJ_ADR_OK, "https://172.16.0.1/", "172.16.0.1", 443, "/"},
	{"https://172.31.255.255/", RP, MH_MAJ_ADR_OK, "https://172.31.255.255/", "172.31.255.255", 443, "/"},
	{"https://192.168.1.7:8443/", RP, MH_MAJ_ADR_OK, "https://192.168.1.7:8443/", "192.168.1.7", 8443, "/"},
	{"https://100.64.0.1/", RP, MH_MAJ_ADR_OK, "https://100.64.0.1/", "100.64.0.1", 443, "/"},
	{"https://[fd00::1]/", RP, MH_MAJ_ADR_OK, "https://[fd00::1]/", "fd00::1", 443, "/"},
	{"https://10.1.2.3/maj", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://10.1.2.3/maj", BL, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://172.16.0.1/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://172.31.255.255/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://192.168.1.7/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://100.64.0.1/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://100.127.255.255/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://[fc00::1]/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	{"https://[fdff:ffff::1]/", 0, MH_MAJ_ADR_PRIVE, nullptr, nullptr, 0, nullptr},
	/* bords des plages privées : juste à côté, c'est public */
	{"https://172.15.255.255/", 0, MH_MAJ_ADR_OK, "https://172.15.255.255/", "172.15.255.255", 443, "/"},
	{"https://172.32.0.0/", 0, MH_MAJ_ADR_OK, "https://172.32.0.0/", "172.32.0.0", 443, "/"},
	{"https://100.63.255.255/", 0, MH_MAJ_ADR_OK, "https://100.63.255.255/", "100.63.255.255", 443, "/"},
	{"https://100.128.0.0/", 0, MH_MAJ_ADR_OK, "https://100.128.0.0/", "100.128.0.0", 443, "/"},
	{"https://11.0.0.0/", 0, MH_MAJ_ADR_OK, "https://11.0.0.0/", "11.0.0.0", 443, "/"},
	{"https://192.169.0.0/", 0, MH_MAJ_ADR_OK, "https://192.169.0.0/", "192.169.0.0", 443, "/"},
	{"https://126.255.255.255/", 0, MH_MAJ_ADR_OK, "https://126.255.255.255/", "126.255.255.255", 443, "/"},
	{"https://128.0.0.0/", 0, MH_MAJ_ADR_OK, "https://128.0.0.0/", "128.0.0.0", 443, "/"},
	{"https://223.255.255.255/", 0, MH_MAJ_ADR_OK, "https://223.255.255.255/", "223.255.255.255", 443, "/"},
	/* ---- jamais admises, même avec les deux options ---- */
	{"https://0.0.0.0/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://0.1.2.3/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://169.254.169.254/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://224.0.0.1/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://240.0.0.1/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://255.255.255.255/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[::]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[fe80::1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[febf::1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[ff02::1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[::ffff:127.0.0.1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[::ffff:7f00:1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[::127.0.0.1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[::7f00:1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://[64:ff9b::7f00:1]/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://localhost/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://LocalHost/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	{"https://hub.localhost/", BL | RP, MH_MAJ_ADR_HOTE_INTERDIT, nullptr, nullptr, 0, nullptr},
	/* ---- vide, longueur ---- */
	{"", 0, MH_MAJ_ADR_VIDE, nullptr, nullptr, 0, nullptr},
	/* ---- schéma ---- */
	{"http://depot.example/", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"http://127.0.0.1/", BL, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"ftp://depot.example/", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"file:///etc/passwd", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"depot.example/maj", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"//depot.example/maj", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"https:/depot.example/", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"https:depot.example", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"https", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"httpss://depot.example/", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"git+https://depot.example/", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	{"javascript:alert(1)", 0, MH_MAJ_ADR_SCHEMA, nullptr, nullptr, 0, nullptr},
	/* ---- identifiant, paramètres, fragment : jamais de secret dans l'adresse ---- */
	{"https://nom@depot.example/", 0, MH_MAJ_ADR_IDENTIFIANT, nullptr, nullptr, 0, nullptr},
	{"https://nom:FACTICE@depot.example/", 0, MH_MAJ_ADR_IDENTIFIANT, nullptr, nullptr, 0, nullptr},
	{"https://@depot.example/", 0, MH_MAJ_ADR_IDENTIFIANT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a@b", 0, MH_MAJ_ADR_IDENTIFIANT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/maj?jeton=FACTICE", 0, MH_MAJ_ADR_PARAMETRES, nullptr, nullptr, 0, nullptr},
	{"https://depot.example?x", 0, MH_MAJ_ADR_PARAMETRES, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/?", 0, MH_MAJ_ADR_PARAMETRES, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/maj#FACTICE", 0, MH_MAJ_ADR_FRAGMENT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example#", 0, MH_MAJ_ADR_FRAGMENT, nullptr, nullptr, 0, nullptr},
	/* ---- caractères ---- */
	{"https://depot.example/a b", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{" https://depot.example/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/ ", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/\n", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/\r\nHost: autre.example", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/\t", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/\x7f", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://d\xc3\xa9p\xc3\xb4t.example/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/\xe2\x80\x8b", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example\\@autre.example/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https:\\\\depot.example/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/%2e%2e/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://depot%2eexample/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	/* ---- hôte ---- */
	{"https://", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https:///maj", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://:8443/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://depot/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example./", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://.depot.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://depot..example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://-depot.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://depot-.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://de_pot.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example,autre.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://*.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.example/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	/* écritures d'IPv4 que certains outils comprennent autrement : toutes refusées */
	{"https://127.1/", BL, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://2130706433/", BL, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://0x7f.0.0.1/", BL, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://0177.0.0.1/", BL, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://127.0.0.01/", BL, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://1.2.3.256/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://1.2.3.4.5/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://1.2.3/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://depot.example.123/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://1.2.3.4x/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	/* IPv6 mal écrites */
	{"https://2001:db8::1/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8::1/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8::1]x/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8:::1]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8::1::2]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8:1:2:3:4:5:6:7]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8:1:2:3:4:5]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8::12345]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8::g]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[fe80::1%25eth0]/", 0, MH_MAJ_ADR_CARACTERE, nullptr, nullptr, 0, nullptr},
	{"https://[depot.example]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[1.2.3.4]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[:1]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	{"https://[1:]/", 0, MH_MAJ_ADR_HOTE, nullptr, nullptr, 0, nullptr},
	/* ---- port ---- */
	{"https://depot.example:/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:0/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:65536/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:99999999999999999999/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:0443/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:44a/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:-1/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:+443/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://depot.example:443:443/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	{"https://[2001:db8::1]:/", 0, MH_MAJ_ADR_PORT, nullptr, nullptr, 0, nullptr},
	/* ---- chemin ---- */
	{"https://depot.example//", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a//b", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a/../b", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/..", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/./a", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a/.", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a;b", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a:b", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a&b=c", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a+b", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/<a>", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/\"a\"", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/$(id)", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
	{"https://depot.example/a'b", 0, MH_MAJ_ADR_CHEMIN, nullptr, nullptr, 0, nullptr},
};

static bool tout_zero(const struct mh_maj_adresse *a)
{
	const unsigned char *p = (const unsigned char *)a;
	for (size_t i = 0; i < sizeof *a; i++)
		if (p[i])
			return false;
	return true;
}

static void essai_table(void)
{
	for (size_t i = 0; i < sizeof CAS / sizeof CAS[0]; i++) {
		const struct cas *c = &CAS[i];
		struct mh_maj_adresse a;
		memset(&a, 0xa5, sizeof a);
		enum mh_maj_adr_code r = mh_maj_adresse_analyser(c->entree, strlen(c->entree), c->options, &a);
		checks++;
		if (r != c->code) {
			failures++;
			fprintf(stderr, "ÉCHEC cas %zu : code %d, attendu %d\n", i, (int)r, (int)c->code);
			continue;
		}
		if (r != MH_MAJ_ADR_OK) {
			CHECK(tout_zero(&a));
			continue;
		}
		checks++;
		if (strcmp(a.norme, c->norme) != 0 || strcmp(a.hote, c->hote) != 0 || a.port != c->port ||
		    strcmp(a.chemin, c->chemin) != 0) {
			failures++;
			fprintf(stderr, "ÉCHEC cas %zu : « %s » port %u chemin « %s » hôte « %s »\n", i, a.norme,
				(unsigned)a.port, a.chemin, a.hote);
			continue;
		}
		/* La forme unique, analysée à nouveau, ne change plus. */
		struct mh_maj_adresse b;
		enum mh_maj_adr_code r2 = mh_maj_adresse_analyser(a.norme, strlen(a.norme), c->options, &b);
		CHECK(r2 == MH_MAJ_ADR_OK);
		CHECK(r2 == MH_MAJ_ADR_OK && memcmp(&a, &b, sizeof a) == 0);
	}
}

/* Le tampon n'a pas à finir par un zéro : seuls les n premiers octets comptent. */
static void essai_sans_zero_final(void)
{
	static const char T[] = "https://depot.example/maj?jeton=FACTICE";
	size_t n = strlen("https://depot.example/maj");
	char *p = malloc(n); /* exactement n octets : ASan signale la moindre lecture au-delà */
	if (!p)
		abort();
	memcpy(p, T, n);
	struct mh_maj_adresse a;
	CHECK(mh_maj_adresse_analyser(p, n, 0, &a) == MH_MAJ_ADR_OK);
	CHECK(strcmp(a.norme, "https://depot.example/maj/") == 0);
	free(p);
	/* Un zéro au milieu est un caractère de contrôle, pas une fin. */
	static const char Z[] = "https://depot.example/\0@autre.example/";
	CHECK(mh_maj_adresse_analyser(Z, sizeof Z - 1, 0, &a) == MH_MAJ_ADR_CARACTERE);
	CHECK(tout_zero(&a));
	/* Pointeur nul avec une longueur nulle : vide, sans rien lire. */
	CHECK(mh_maj_adresse_analyser(nullptr, 0, 0, &a) == MH_MAJ_ADR_VIDE);
	CHECK(mh_maj_adresse_analyser(nullptr, 5, 0, &a) == MH_MAJ_ADR_VIDE);
}

static void essai_longueurs(void)
{
	struct mh_maj_adresse a;
	char *s = malloc(MH_MAJ_ADR_MAX + 2);
	if (!s)
		abort();
	/* Juste à la limite : accepté ; un octet de plus : refusé. La forme unique compte aussi
	 * (trouvé par le fuzz : une adresse de 1024 octets sans « / » final donnait une forme unique
	 * de 1025 octets, refusée quand on l'analysait à nouveau). */
	static const char D[] = "https://depot.example/";
	size_t d = sizeof D - 1;
	memcpy(s, D, d);
	memset(s + d, 'a', MH_MAJ_ADR_MAX + 1 - d);
	CHECK(mh_maj_adresse_analyser(s, MH_MAJ_ADR_MAX, 0, &a) == MH_MAJ_ADR_LONGUEUR);
	CHECK(tout_zero(&a));
	CHECK(mh_maj_adresse_analyser(s, MH_MAJ_ADR_MAX - 1, 0, &a) == MH_MAJ_ADR_OK);
	CHECK(strlen(a.norme) == MH_MAJ_ADR_MAX); /* avec le « / » final ajouté */
	struct mh_maj_adresse b;
	CHECK(mh_maj_adresse_analyser(a.norme, strlen(a.norme), 0, &b) == MH_MAJ_ADR_OK);
	CHECK(memcmp(&a, &b, sizeof a) == 0);
	s[MH_MAJ_ADR_MAX - 1] = '/';
	CHECK(mh_maj_adresse_analyser(s, MH_MAJ_ADR_MAX, 0, &a) == MH_MAJ_ADR_OK);
	CHECK(strlen(a.norme) == MH_MAJ_ADR_MAX);
	s[MH_MAJ_ADR_MAX - 1] = 'a';
	CHECK(mh_maj_adresse_analyser(s, MH_MAJ_ADR_MAX + 1, 0, &a) == MH_MAJ_ADR_LONGUEUR);
	CHECK(tout_zero(&a));
	free(s);

	/* Nom de 253 octets : accepté ; 254 : refusé. Étiquette de 63 : acceptée. */
	char h[400] = "https://";
	size_t k = 8;
	for (int e = 0; e < 3; e++) {
		memset(h + k, 'a', 63);
		k += 63;
		h[k++] = '.';
	}
	memset(h + k, 'b', 53);
	k += 53; /* 3 × 64 + 53 = 245 */
	memcpy(h + k, ".example", 8);
	k += 8; /* 253 */
	CHECK(mh_maj_adresse_analyser(h, k, 0, &a) == MH_MAJ_ADR_OK);
	CHECK(strlen(a.hote) == 253);
	char h2[400];
	memcpy(h2, h, 8 + 3 * 64);
	memset(h2 + 8 + 3 * 64, 'b', 54); /* une lettre de plus : 254 */
	memcpy(h2 + 8 + 3 * 64 + 54, ".example", 8);
	CHECK(mh_maj_adresse_analyser(h2, k + 1, 0, &a) == MH_MAJ_ADR_HOTE);
	/* Étiquette de 64 lettres : refusée. */
	char h3[100] = "https://";
	memset(h3 + 8, 'a', 64);
	memcpy(h3 + 72, ".example", 8);
	CHECK(mh_maj_adresse_analyser(h3, 80, 0, &a) == MH_MAJ_ADR_HOTE);
}

/* Les phrases de refus existent pour tous les codes et ne contiennent rien de l'adresse. */
static void essai_raisons(void)
{
	for (int c = 0; c < MH_MAJ_ADR_NB_CODES; c++) {
		const char *r = mh_maj_adresse_raison((enum mh_maj_adr_code)c);
		CHECK(r != nullptr && r[0] != '\0');
		CHECK(r != nullptr && !strstr(r, "FACTICE") && !strstr(r, "%s"));
		for (int d = 0; d < c; d++)
			CHECK(r != mh_maj_adresse_raison((enum mh_maj_adr_code)d));
	}
	CHECK(mh_maj_adresse_raison((enum mh_maj_adr_code)-1) != nullptr);
	CHECK(mh_maj_adresse_raison((enum mh_maj_adr_code)9999) != nullptr);
}

/* Toute adresse acceptée sans option l'est aussi avec, et rend la même forme. */
static void essai_options_monotones(void)
{
	for (size_t i = 0; i < sizeof CAS / sizeof CAS[0]; i++) {
		if (CAS[i].options != 0 || CAS[i].code != MH_MAJ_ADR_OK)
			continue;
		struct mh_maj_adresse a, b;
		CHECK(mh_maj_adresse_analyser(CAS[i].entree, strlen(CAS[i].entree), 0, &a) == MH_MAJ_ADR_OK);
		CHECK(mh_maj_adresse_analyser(CAS[i].entree, strlen(CAS[i].entree), BL | RP, &b) == MH_MAJ_ADR_OK);
		CHECK(strcmp(a.norme, b.norme) == 0);
	}
}

int main(void)
{
	essai_table();
	essai_sans_zero_final();
	essai_longueurs();
	essai_raisons();
	essai_options_monotones();
	printf("test_maj_adresse : %d vérifications, %d échec(s), %zu cas dans la table\n", checks, failures,
	       sizeof CAS / sizeof CAS[0]);
	return failures ? 1 : 0;
}
