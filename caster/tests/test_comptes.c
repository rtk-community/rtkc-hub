// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du fichier des comptes des rovers (extension, docs/extensions/acces.md) : format,
// refus, groupes, droits, plafond de sessions lu, calcul factice pour un nom inconnu. Mots de
// passe d'essai visiblement factices ; empreintes produites par la libcrypt du système
// (perl crypt) et par « openssl passwd ».

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acces/comptes.h"
#include "harnais.h"

#define H_ALICE "$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1"
#define H_BOB "$6$rounds=20000$selbob$XFPpVMoPBaB0hZISG3Yb2Fh3W7bdf9Vk2NEcvD2M641M.GFI3Wtd.PYWLFmw8ytVNOfJF7KWHNrrjicwum1Xo0"
#define H_CAROLE "$5$selcarole$TKCGflhHftoooQyxKd5XCnfJ8GjTVjQRGM85X.8Bg.A"
#define H_EVE "$6$rounds=20000$seleve$TBCr3BoneSR.R9EfI30dhaxg2mO.h7pGihTVjW1Gt8N2Rf4ZEp7XoI4vgjQwXohN2jbHJ1SEJQPqKpR.nXwzD1"
#define H_6 "$6$sel6$c39BJCehn3GHFmrz.NZM46BXPXauZdCfa6SjR0iwGDjKfjLyrPPCeKurWpMDTtFqgDc.AbGhzrRlAg/JYadJ8."

static const char EXEMPLE[] = "# comptes d'essai\n"
			      "user:alice:" H_ALICE ":1:@nord,BASE9\r\n"
			      "user:bob:" H_BOB ":-1:BASE2\n"
			      "\n"
			      "user:carole:" H_CAROLE ":0:*\n"
			      "user:eve:" H_EVE ":2:*\n"
			      "group:nord:BASE1,NEAR\n"
			      "group:vide:\n";

[[nodiscard]] static bool lire(const char *texte, struct table_comptes *t, struct erreur *err)
{
	bool ok = comptes_lire_texte(texte, strlen(texte), t, err);
	if (!ok) {
		fprintf(stderr, "    %lu: %s\n", err->ligne, err->texte);
	}
	return ok;
}

// Le texte est refusé, à la ligne attendue, avec un message qui contient `motif`.
static void refus(const char *texte, unsigned long ligne, const char *motif)
{
	struct table_comptes t;
	struct erreur err;
	bool ok = comptes_lire_texte(texte, strlen(texte), &t, &err);
	VERIFIE(!ok);
	VERIFIE(t.comptes == nullptr && t.nb == 0 && t.groupes == nullptr);
	VERIFIE_ENTIERS(err.ligne, ligne);
	if (strstr(err.texte, motif) == nullptr) {
		fprintf(stderr, "    message « %s », attendu « %s »\n", err.texte, motif);
		VERIFIE(strstr(err.texte, motif) != nullptr);
	}
	// Jamais le contenu lu dans le message.
	VERIFIE(strstr(err.texte, "SECRET") == nullptr);
	comptes_liberer(&t);
}

static void essai_exemple(void)
{
	struct table_comptes t;
	struct erreur err;
	VERIFIE(lire(EXEMPLE, &t, &err));
	VERIFIE_ENTIERS(t.nb, 4);
	VERIFIE_ENTIERS(t.nb_groupes, 2);
	VERIFIE_ENTIERS(t.avertissements.nb, 1); // groupe vide
	const struct compte *a = comptes_chercher(&t, "alice");
	VERIFIE(a != nullptr);
	VERIFIE_ENTIERS(a->sessions_max, 1);
	VERIFIE_ENTIERS(a->numero, 2);
	VERIFIE(comptes_droit(&t, a, "BASE1"));
	VERIFIE(comptes_droit(&t, a, "NEAR"));
	VERIFIE(comptes_droit(&t, a, "BASE9"));
	VERIFIE(!comptes_droit(&t, a, "BASE2"));
	VERIFIE(!comptes_droit(&t, a, "base1")); // casse comprise
	VERIFIE(!comptes_droit(&t, a, "BASE"));
	const struct compte *b = comptes_chercher(&t, "bob");
	VERIFIE(b != nullptr && b->sessions_max == COMPTES_SANS_LIMITE);
	VERIFIE(comptes_droit(&t, b, "BASE2") && !comptes_droit(&t, b, "BASE1"));
	const struct compte *e = comptes_chercher(&t, "eve");
	VERIFIE(e != nullptr && e->tous && comptes_droit(&t, e, "N'IMPORTE"));
	VERIFIE(comptes_chercher(&t, "inconnu") == nullptr);
	VERIFIE(comptes_chercher(&t, "Alice") == nullptr);
	VERIFIE(comptes_chercher(&t, "") == nullptr);
	comptes_liberer(&t);
	comptes_liberer(&t); // deux fois : sans effet
}

static void essai_verifier(void)
{
	struct table_comptes t;
	struct erreur err;
	VERIFIE(lire(EXEMPLE, &t, &err));
	const struct compte *c;
	VERIFIE_ENTIERS(comptes_verifier(&t, "alice", "mdp-rover-alice", 15, "BASE1", &c), COMPTES_ACCEPTE);
	VERIFIE(c != nullptr && strcmp(c->nom, "alice") == 0);
	VERIFIE_ENTIERS(comptes_verifier(&t, "alice", "mdp-rover-alice", 15, "BASE2", &c), COMPTES_SANS_DROIT);
	VERIFIE(c != nullptr);
	VERIFIE_ENTIERS(comptes_verifier(&t, "alice", "mdp-rover-alicf", 15, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE(c == nullptr);
	VERIFIE_ENTIERS(comptes_verifier(&t, "alice", "mdp-rover-alic", 14, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "inconnu", "mdp-rover-alice", 15, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE(c == nullptr);
	VERIFIE_ENTIERS(comptes_verifier(&t, "bob", "mdp-rover-alice", 15, "BASE2", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "bob", "mdp-rover-bob", 13, "BASE2", &c), COMPTES_ACCEPTE);
	// Compte désactivé : mot de passe juste, refusé quand même ; faux : refus ordinaire.
	VERIFIE_ENTIERS(comptes_verifier(&t, "carole", "mdp-rover-carole", 16, "BASE1", &c), COMPTES_DESACTIVE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "carole", "faux", 4, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "eve", "mdp-rover-eve", 13, "TOUT", &c), COMPTES_ACCEPTE);
	// Mot de passe trop long : refusé (sans calcul, pour un nom connu comme inconnu).
	char long_mdp[SHACRYPT_MOT_DE_PASSE_MAX + 2];
	memset(long_mdp, 'a', sizeof long_mdp);
	VERIFIE_ENTIERS(comptes_verifier(&t, "eve", long_mdp, sizeof long_mdp, "TOUT", &c), COMPTES_REFUSE);
	comptes_liberer(&t);

	// Table vide : tout est refusé, sans calcul.
	VERIFIE(lire("# rien\n", &t, &err));
	unsigned long avant = shacrypt_nb_calculs();
	VERIFIE_ENTIERS(comptes_verifier(&t, "alice", "x", 1, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), avant);
	comptes_liberer(&t);
}

// Nom inconnu : un calcul d'empreinte quand même, avec les réglages les plus répandus (ici
// $6$ à 20 000 tours : alice, bob, eve), pour ne rien dire de l'existence du nom.
static void essai_factice(void)
{
	struct table_comptes t;
	struct erreur err;
	VERIFIE(lire(EXEMPLE, &t, &err));
	VERIFIE(t.factice_present);
	VERIFIE_ENTIERS(t.factice.algo, SHACRYPT_SHA512);
	VERIFIE_ENTIERS(t.factice.tours, 20000);
	const struct compte *c;
	unsigned long avant = shacrypt_nb_calculs();
	VERIFIE_ENTIERS(comptes_verifier(&t, "inconnu", "mdp-rover-alice", 15, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), avant + 1);
	VERIFIE_ENTIERS(comptes_verifier(&t, "alice", "faux", 4, "BASE1", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), avant + 2);
	comptes_liberer(&t);

	// Majorité de $5$ par défaut : la factice suit.
	VERIFIE(lire("user:a:" H_6 ":1:*\nuser:b:" H_CAROLE ":1:*\nuser:c:" H_CAROLE ":1:*\n", &t, &err));
	VERIFIE_ENTIERS(t.factice.algo, SHACRYPT_SHA256);
	VERIFIE_ENTIERS(t.factice.tours, SHACRYPT_TOURS_DEFAUT);
	comptes_liberer(&t);
}

static void essai_refus(void)
{
	refus("user:alice:SECRETclair:1:*\n", 1, "mot de passe en clair refusé");
	refus("user:alice::1:*\n", 1, "mot de passe en clair refusé");
	refus("user:alice:$y$j9T$PKvK4SECRET$BhlxTB:1:*\n", 1, "empreinte $y$ refusée");
	refus("user:alice:$2b$05$abcdSECRETlq:1:*\n", 1, "empreinte $2b$ refusée");
	refus("user:alice:$2b$12$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhqlq:1:*\n", 1, "coût bcrypt");
	refus("user:alice:$1$abcdefgh$gTBBSECRET:1:*\n", 1, "non pris en charge");
	refus("user:alice:$6$sel6$c39BJCehn3:1:*\n", 1, "empreinte $6$ refusée");
	refus("user:alice:$6$rounds=200000$sel$" "c39BJCehn3GHFmrz.NZM46BXPXauZdCfa6SjR0iwGDjKfjLyrPPCeKurWpMDTtFqgDc.AbGhzrRlAg/JYadJ8."
	      ":1:*\n", 1, "tours");
	refus("user:alice:" H_6 ":1\n", 1, "4 champ(s)");
	refus("user:alice:" H_6 ":1:*:x\n", 1, "6 champ(s)");
	refus("group:nord\n", 1, "2 champ(s)");
	refus("group:nord:A:B\n", 1, "4 champ(s)");
	refus("utilisateur:alice:" H_6 ":1:*\n", 1, "type inconnu");
	refus("User:alice:" H_6 ":1:*\n", 1, "type inconnu");
	refus(" user:alice:" H_6 ":1:*\n", 1, "espace");
	refus("user:alice:" H_6 ":1:BASE1, BASE2\n", 1, "espace");
	refus("user:alice:" H_6 ":1:BASE1\tBASE2\n", 1, "caractère de contrôle");
	refus("user::" H_6 ":1:*\n", 1, "nom de compte vide");
	refus("user:alice:" H_6 ":-2:*\n", 1, "sessions");
	refus("user:alice:" H_6 ":1000001:*\n", 1, "sessions");
	refus("user:alice:" H_6 ":01:*\n", 1, "sessions");
	refus("user:alice:" H_6 ":+1:*\n", 1, "sessions");
	refus("user:alice:" H_6 "::*\n", 1, "sessions");
	refus("user:alice:" H_6 ":un:*\n", 1, "sessions");
	refus("user:alice:" H_6 ":99999999999999999999:*\n", 1, "sessions");
	refus("user:alice:" H_6 ":1:BASE1,,BASE2\n", 1, "élément vide");
	refus("user:alice:" H_6 ":1:BASE1,\n", 1, "élément vide");
	refus("user:alice:" H_6 ":1:@\n", 1, "élément vide");
	refus("user:alice:" H_6 ":1:@sud\n", 1, "groupe inconnu");
	refus("group:nord:BASE1\nuser:alice:" H_6 ":1:@Nord\n", 2, "groupe inconnu");
	refus("group:nord:BASE1,*\n", 1, "« * »");
	refus("group:nord:@sud\n", 1, "« @… »");
	refus("group:no,rd:BASE1\n", 1, "nom de groupe");
	refus("group::BASE1\n", 1, "nom de groupe");
	refus("user:alice:" H_6 ":1:*\nuser:alice:" H_CAROLE ":1:*\n", 2, "compte en double (même nom que ligne 1)");
	refus("group:g:A\ngroup:g:B\n", 2, "groupe en double (même nom que ligne 1)");
	refus("# SECRET\nuser:alice:" H_6 ":1:*\n\x01\n", 3, "caractère de contrôle");

	char ligne[COMPTES_LIGNE_MAX + 32];
	snprintf(ligne, sizeof ligne, "user:alice:%s:1:", H_6);
	size_t l = strlen(ligne);
	memset(ligne + l, 'A', sizeof ligne - l - 2);
	ligne[sizeof ligne - 2] = '\n';
	ligne[sizeof ligne - 1] = '\0';
	refus(ligne, 1, "ligne trop longue");

	char nom[COMPTES_NOM_MAX + 64];
	memset(nom, 'n', COMPTES_NOM_MAX + 1);
	nom[COMPTES_NOM_MAX + 1] = '\0';
	char texte[512];
	snprintf(texte, sizeof texte, "user:%s:%s:1:*\n", nom, H_6);
	refus(texte, 1, "trop long");
	nom[COMPTES_NOM_MAX] = '\0'; // 128 octets : admis
	snprintf(texte, sizeof texte, "user:%s:%s:1:*\n", nom, H_6);
	struct table_comptes t;
	struct erreur err;
	VERIFIE(lire(texte, &t, &err));
	VERIFIE(comptes_chercher(&t, nom) != nullptr);
	comptes_liberer(&t);

	char montage[COMPTES_MONTAGE_MAX + 2];
	memset(montage, 'M', COMPTES_MONTAGE_MAX + 1);
	montage[COMPTES_MONTAGE_MAX + 1] = '\0';
	snprintf(texte, sizeof texte, "user:a:%s:1:%s\n", H_6, montage);
	refus(texte, 1, "trop long");
	snprintf(texte, sizeof texte, "group:g:%s\n", montage);
	refus(texte, 1, "trop long");
}

static void essai_forme(void)
{
	struct table_comptes t;
	struct erreur err;
	// Groupe écrit après son usage ; dernière ligne sans fin ; nom avec « @ » et « , » admis.
	VERIFIE(lire("user:alice@essai.invalid:" H_6 ":-1:@g,X\ngroup:g:B,A", &t, &err));
	const struct compte *c = comptes_chercher(&t, "alice@essai.invalid");
	VERIFIE(c != nullptr && comptes_droit(&t, c, "A") && comptes_droit(&t, c, "B") && comptes_droit(&t, c, "X"));
	VERIFIE(!comptes_droit(&t, c, "C"));
	comptes_liberer(&t);
	VERIFIE(lire("user:a,b:" H_6 ":0:\n", &t, &err));
	VERIFIE_ENTIERS(t.avertissements.nb, 1); // compte sans aucun droit
	c = comptes_chercher(&t, "a,b");
	VERIFIE(c != nullptr && !comptes_droit(&t, c, "A"));
	comptes_liberer(&t);
	// Fichier vide, commentaires seuls.
	VERIFIE(lire("", &t, &err));
	VERIFIE_ENTIERS(t.nb, 0);
	VERIFIE(!t.factice_present);
	comptes_liberer(&t);
	// Mot de passe vérifié pour $5$ et $6$ par défaut (empreintes d'openssl passwd).
	VERIFIE(lire("user:six:" H_6 ":1:*\nuser:cinq:$5$sel5$unXd9I0ALO4asryXYhN3GTNug6KHsH/Hgf4kqkQ0Mf3:1:*\n", &t, &err));
	VERIFIE_ENTIERS(comptes_verifier(&t, "six", "pw-6", 4, "M", &c), COMPTES_ACCEPTE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "cinq", "pw-5", 4, "M", &c), COMPTES_ACCEPTE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "cinq", "pw-6", 4, "M", &c), COMPTES_REFUSE);
	comptes_liberer(&t);
	// yescrypt et bcrypt (libxcrypt) ; classes de coût différentes pour l'empreinte factice.
	VERIFIE(lire("user:y:$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$jN/9a1SA59btSBt1pSd0a28TzNrzR3no/oM9.BhlxTB:1:*\n"
		     "user:b:$2b$05$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhqlq:1:*\n"
		     "user:b2:$2b$05$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW:1:*\n", &t, &err));
	VERIFIE_ENTIERS(comptes_verifier(&t, "y", "pw-y", 4, "M", &c), COMPTES_ACCEPTE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "b", "pw-b", 4, "M", &c), COMPTES_ACCEPTE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "b2", "U*U", 3, "M", &c), COMPTES_ACCEPTE);
	VERIFIE_ENTIERS(comptes_verifier(&t, "y", "pw-b", 4, "M", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(t.factice.algo, SHACRYPT_BCRYPT); // le plus répandu : $2b$ coût 5
	unsigned long n0 = shacrypt_nb_calculs();
	VERIFIE_ENTIERS(comptes_verifier(&t, "inconnu", "pw-b", 4, "M", &c), COMPTES_REFUSE);
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), n0 + 1); // calcul factice bcrypt
	comptes_liberer(&t);
	// Trop gros.
	VERIFIE(!comptes_lire_texte("", (size_t)COMPTES_TAILLE_MAX + 1, &t, &err));
	VERIFIE(strstr(err.texte, "trop gros") != nullptr);
	// Fichier réel d'exemple du dépôt.
	VERIFIE(comptes_lire_fichier("tests/donnees/rover.auth", &t, &err));
	VERIFIE(t.nb >= 1);
	comptes_liberer(&t);
	VERIFIE(!comptes_lire_fichier("tests/donnees/absent-rover.auth", &t, &err));
}

// Ligne « public » : points de montage servis sans compte, exceptions « !… », groupes résolus
// où qu'ils soient écrits ; comptes inchangés.
static void essai_public(void)
{
	struct table_comptes t;
	struct erreur err;
	// Sans ligne « public » : rien n'est public (comportement d'avant).
	VERIFIE(lire(EXEMPLE, &t, &err));
	VERIFIE(!t.public_present);
	VERIFIE(!comptes_public(&t, "BASE1") && !comptes_public(&t, "NEAR"));
	comptes_liberer(&t);
	// Tout public sauf BASE7 et le groupe prives (écrit après la ligne « public »).
	static const char TOUT_SAUF[] = "public:*,!BASE7,!@prives\n"
					"user:alice:" H_ALICE ":1:BASE7\n"
					"group:prives:BASE8,BASE9\n";
	VERIFIE(lire(TOUT_SAUF, &t, &err));
	VERIFIE(t.public_present);
	VERIFIE_ENTIERS(t.nb, 1);
	VERIFIE(comptes_public(&t, "BASE1"));
	VERIFIE(comptes_public(&t, "NEAR"));
	VERIFIE(!comptes_public(&t, "BASE7"));
	VERIFIE(!comptes_public(&t, "BASE8"));
	VERIFIE(!comptes_public(&t, "BASE9"));
	VERIFIE(comptes_public(&t, "base7")); // casse comprise
	const struct compte *e;
	VERIFIE(comptes_verifier(&t, "alice", "mdp-rover-alice", 15, "BASE7", &e) == COMPTES_ACCEPTE);
	VERIFIE_ENTIERS(t.avertissements.nb, 0);
	comptes_liberer(&t);
	// Liste positive : seuls BASE1 et le groupe nord ; une exception l'emporte.
	VERIFIE(lire("group:nord:BASE2,BASE3\npublic:BASE1,@nord,!BASE3\n", &t, &err));
	VERIFIE(comptes_public(&t, "BASE1") && comptes_public(&t, "BASE2"));
	VERIFIE(!comptes_public(&t, "BASE3") && !comptes_public(&t, "BASE4"));
	VERIFIE_ENTIERS(t.nb, 0);
	comptes_liberer(&t);
	// Exceptions seules : rien de public, un avertissement.
	VERIFIE(lire("public:!BASE1\n", &t, &err));
	VERIFIE(t.public_present && !comptes_public(&t, "BASE1") && !comptes_public(&t, "BASE2"));
	VERIFIE_ENTIERS(t.avertissements.nb, 1);
	comptes_liberer(&t);
	// « !* » : tout excepté.
	VERIFIE(lire("public:*,!*\n", &t, &err));
	VERIFIE(!comptes_public(&t, "BASE1"));
	comptes_liberer(&t);
	// Refus.
	refus("public:\n", 1, "liste vide");
	refus("public\n", 1, "1 champ(s)");
	refus("public:*:BASE1\n", 1, "3 champ(s)");
	refus("public:*\npublic:BASE1\n", 2, "ligne « public » en double (même rôle que ligne 1)");
	refus("public:*,!\n", 1, "élément vide");
	refus("public:*,,BASE1\n", 1, "élément vide");
	refus("public:!@sud\n", 1, "groupe inconnu");
	refus("public:@sud\n", 1, "groupe inconnu");
	refus("public:!!BASE1\n", 1, "« ! » doublé");
	refus("public:* \n", 1, "espace");
	refus("Public:*\n", 1, "type inconnu");
}

int main(void) // nodiscard: non, point d'entrée du programme d'essai
{
	ESSAI(essai_exemple);
	ESSAI(essai_verifier);
	ESSAI(essai_factice);
	ESSAI(essai_refus);
	ESSAI(essai_forme);
	ESSAI(essai_public);
	return harnais_bilan();
}
