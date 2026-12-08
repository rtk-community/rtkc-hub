// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la lecture de blocklist (docs/contrats/auth.md, § blocklist), dont tous les fichiers
// réels connus. À lancer depuis la racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "acces/blocklist.h"
#include "harnais.h"

#define FAB "tests/donnees/fabriquees/"

[[nodiscard]] static bool charger(const char *chemin, struct blocklist *b)
{
	struct erreur err;
	bool ok = blocklist_lire_fichier(chemin, b, &err);
	if (!ok) {
		fprintf(stderr, "    %s:%lu: %s\n", chemin, err.ligne, err.texte);
	}
	return ok;
}

[[nodiscard]] static bool lire(const char *texte, struct blocklist *b)
{
	struct erreur err;
	bool ok = blocklist_lire_texte(texte, strlen(texte), b, &err);
	if (!ok) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
	}
	return ok;
}

static void essai_fichiers_reels(void)
{
	struct blocklist b;
	VERIFIE(charger("banc/config/rtkc/blocklist", &b));
	VERIFIE_ENTIERS(b.nb, 2);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.9"), 0); // 04 et 07 : coupée sans réponse
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.1"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8::1"), BLOCKLIST_SANS_LIMITE);
	blocklist_liberer(&b);

	// Jeux fabriqués pour ce dépôt (adresses de documentation, RFC 5737 et RFC 3849).
	VERIFIE(charger(FAB "blocage-tabulations.txt", &b)); // séparateur : tabulations
	VERIFIE_ENTIERS(b.nb, 2);
	VERIFIE_ENTIERS(b.avertissements.nb, 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.0.2.66"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8::66"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.0.2.67"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8::67"), BLOCKLIST_SANS_LIMITE);
	blocklist_liberer(&b);

	VERIFIE(charger(FAB "blocage-quotas.txt", &b)); // espaces, préfixes imbriqués, désordre
	VERIFIE_ENTIERS(b.nb, 7);
	VERIFIE_ENTIERS(b.avertissements.nb, 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "203.0.113.9"), 8);   // 0.0.0.0/0
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.1"), BLOCKLIST_SANS_LIMITE); // 127.0.0.0/8 -1
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "198.51.100.3"), 2);  // /24
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "198.51.100.200"), 5); // /25, plus long
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "198.51.100.7"), 0);  // adresse seule, plus longue encore
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8:5::1"), 4); // 2001:db8::/32
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8:1::9"), 1); // 2001:db8:1::/48
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "::1"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "fe80::1"), BLOCKLIST_SANS_LIMITE); // aucune règle IPv6
	blocklist_liberer(&b);

	VERIFIE(charger(FAB "blocage-commente.txt", &b)); // commentaires, lignes vides, CRLF
	VERIFIE_ENTIERS(b.nb, 5);
	VERIFIE_ENTIERS(b.avertissements.nb, 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "10.20.30.40"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "10.99.0.1"), 3);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "172.16.5.5"), 12);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.168.10.10"), 1);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8:aa::1"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "198.18.0.1"), BLOCKLIST_SANS_LIMITE);
	blocklist_liberer(&b);

	VERIFIE(charger("tests/donnees/deploy-blocklist", &b));
	VERIFIE_ENTIERS(b.nb, 2);
	VERIFIE_ENTIERS(b.avertissements.nb, 0);
	blocklist_liberer(&b);
}

// Règles observées sur l'actuel (sondes p8 et p8b, docs/contrats/auth.md).
static void essai_regles(void)
{
	struct blocklist b;
	// Préfixe le plus long, quel que soit l'ordre des lignes.
	VERIFIE(lire("127.0.0.0/8 1\n127.0.0.5 3\n", &b));
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.5"), 3);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.6"), 1);
	blocklist_liberer(&b);
	VERIFIE(lire("127.0.0.5 3\n127.0.0.0/8 1\n", &b));
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.5"), 3);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.6"), 1);
	blocklist_liberer(&b);
	// Même préfixe deux fois : la dernière ligne.
	VERIFIE(lire("127.0.0.5 1\n127.0.0.5 3\n", &b));
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.5"), 3);
	blocklist_liberer(&b);
	// Préfixe /0, /24, IPv6 ; CRLF, espaces en tête, commentaires et lignes vides.
	VERIFIE(lire("# c\n\n0.0.0.0/0 300\r\n  127.0.0.5 0\n2001:db8::/32 5\n::/0 7\n", &b));
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "1.2.3.4"), 300);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "127.0.0.5"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8:1::9"), 5);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db9::9"), 7);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "pas-une-adresse"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(b.avertissements.nb, 0);
	blocklist_liberer(&b);
	// Préfixes non alignés sur un bit : /23, /12.
	VERIFIE(lire("192.0.0.0/23 4\n172.16.0.0/12 2\n", &b));
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.0.1.200"), 4);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.0.2.1"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "172.31.255.255"), 2);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "172.32.0.0"), BLOCKLIST_SANS_LIMITE);
	blocklist_liberer(&b);
	// Adresse IPv4 écrite en IPv6 (« ::ffff:a.b.c.d ») : la même adresse que a.b.c.d, dans une
	// règle comme dans une adresse cherchée. Une règle IPv4 s'applique donc à l'adresse écrite en
	// IPv6 (annoncée ainsi par une ligne PROXY TCP6 ou un X-Forwarded-For), et l'inverse.
	VERIFIE(lire("192.0.2.9 0\n::ffff:192.0.2.66 0\n::ffff:198.51.100.0/120 3\n::/0 7\n", &b));
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.0.2.9"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "::ffff:192.0.2.9"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "192.0.2.66"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "::ffff:192.0.2.66"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "198.51.100.77"), 3);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "::ffff:198.51.100.77"), 3);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "198.51.101.1"), BLOCKLIST_SANS_LIMITE); // pas la règle « ::/0 »
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "::ffff:198.51.101.1"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "2001:db8::1"), 7);
	VERIFIE_ENTIERS(b.regles[1].famille, AF_INET);
	VERIFIE_ENTIERS(b.regles[1].longueur, 32);
	VERIFIE_ENTIERS(b.regles[2].famille, AF_INET);
	VERIFIE_ENTIERS(b.regles[2].longueur, 24);
	blocklist_liberer(&b);
	// Préfixe plus court que 96 bits, ou autre que « ::ffff: » : une règle IPv6 ordinaire.
	VERIFIE(lire("::ffff:0:0/96 4\n::fffe:192.0.2.9 5\n::/95 6\n", &b));
	VERIFIE_ENTIERS(b.regles[0].famille, AF_INET);
	VERIFIE_ENTIERS(b.regles[0].longueur, 0);
	VERIFIE_ENTIERS(b.regles[1].famille, AF_INET6);
	VERIFIE_ENTIERS(b.regles[2].famille, AF_INET6);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "203.0.113.5"), 4);
	VERIFIE_ENTIERS(blocklist_quota_texte(&b, "::fffe:192.0.2.9"), 5);
	blocklist_liberer(&b);
}

static void refuse_n(const char *texte, unsigned long ligne, const char *fragment, const char *fichier,
		     int ligne_source)
{
	struct blocklist b;
	struct erreur err;
	bool ok = blocklist_lire_texte(texte, strlen(texte), &b, &err);
	harnais_verifier(!ok, "blocklist refusée", fichier, ligne_source);
	if (ok) {
		blocklist_liberer(&b);
		return;
	}
	harnais_verifier_entiers((long long)err.ligne, (long long)ligne, "ligne de l'erreur", fichier, ligne_source);
	bool trouve = strstr(err.texte, fragment) != nullptr;
	harnais_verifier(trouve, fragment, fichier, ligne_source);
	if (!trouve) {
		fprintf(stderr, "    message : %s\n", err.texte);
	}
	harnais_verifier(strstr(err.texte, "SECRET") == nullptr, "aucune valeur dans le message", fichier,
			 ligne_source);
	harnais_verifier(b.regles == nullptr && b.nb == 0, "vide après échec", fichier, ligne_source);
}

#define REFUSE(t, ligne, fragment) refuse_n((t), (ligne), (fragment), __FILE__, __LINE__)

static void essai_refus(void)
{
	// Comme l'actuel (« Invalid line N in blocklist ») : un ou trois champs.
	REFUSE("127.0.0.5\n", 1, "1 champ(s) au lieu de 2");
	REFUSE("# c\n127.0.0.5 0 SECRET\n", 2, "3 champ(s)");
	REFUSE("127.0.0.5\t0 # bloqué\n", 1, "4 champ(s)");
	REFUSE("127.0.0.5 0\x01\n", 1, "caractère de contrôle");
	// Lignes que l'actuel ignore en silence ou lit « sans limite » : ici, tout le fichier est
	// refusé avec la ligne (une règle ignorée laisserait l'adresse ouverte ; écart voulu).
	REFUSE("127.0.0.1 -1\nSECRET 0\n", 2, "adresse illisible : règle refusée");
	REFUSE("127.1 1\n", 1, "adresse illisible");
	REFUSE("127.0.0.5/24 0\n", 1, "bits d'hôte non nuls après le préfixe");
	REFUSE("192.0.3.0/23 4\n", 1, "bits d'hôte non nuls"); // 192.0.3.0 : bit 23 à 1
	REFUSE("127.0.0.5/33 0\n", 1, "longueur de préfixe invalide");
	REFUSE("::/129 0\n", 1, "longueur de préfixe invalide");
	REFUSE("10.0.0.0/+8 0\n", 1, "longueur de préfixe invalide");
	REFUSE("10.0.0.0/ 0\n", 1, "longueur de préfixe invalide");
	REFUSE("127.0.0.5 SECRET\n", 1, "quota illisible");
	REFUSE("127.0.0.5 1x\n", 1, "quota illisible"); // l'actuel lit 1
	REFUSE("127.0.0.5 -2\n", 1, "quota hors de -1 à 2147483647"); // l'actuel : sans limite
	REFUSE("127.0.0.5 2147483648\n", 1, "quota hors de");
	REFUSE("127.0.0.6 99999999999999999999999\n", 1, "quota hors de");
	char long_champ[200];
	snprintf(long_champ, sizeof long_champ, "%0120d 1\n", 0);
	REFUSE(long_champ, 1, "champ trop long");
	char t[BLOCKLIST_LIGNE_MAX + 3];
	memset(t, ' ', sizeof t - 1);
	t[sizeof t - 1] = '\0';
	REFUSE(t, 1, "ligne trop longue");
	struct blocklist b;
	struct erreur err;
	VERIFIE(!blocklist_lire_texte("", (size_t)BLOCKLIST_TAILLE_MAX + 1, &b, &err));
	VERIFIE(!blocklist_lire_fichier("tests/donnees/absent", &b, &err));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_fichiers_reels);
	ESSAI(essai_regles);
	ESSAI(essai_refus);
	return harnais_bilan();
}
