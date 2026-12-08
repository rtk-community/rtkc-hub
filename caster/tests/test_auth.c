// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de source.auth / host.auth et des empreintes crypt(3) SHA-256/SHA-512
// (docs/contrats/auth.md), dont tous les fichiers réels connus. Mots de passe d'essai factices.
// À lancer depuis la racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acces/auth.h"
#include "acces/shacrypt.h"
#include "harnais.h"

#define BANC "banc/config/rtkc/"
#define FAB "tests/donnees/fabriquees/"

// Empreinte du banc (BASE2, mot de passe « motdepasse-base2 », sel « bancsel »).
#define EMPREINTE_BANC                                                                             \
	"$6$bancsel$0ZpoomDgd9gBFsE0kDhebRg6HvmOQcrOxO11U8JsDfojnL2mSXdnxgV3Jvo4oVu3RIo3jfzvTtoWiH4chml/d/"

[[nodiscard]] static bool charger(const char *chemin, struct table_auth *t)
{
	struct erreur err;
	bool ok = auth_lire_fichier(chemin, t, &err);
	if (!ok) {
		fprintf(stderr, "    %s:%lu: %s\n", chemin, err.ligne, err.texte);
	}
	return ok;
}

[[nodiscard]] static bool source_ok(const struct table_auth *t, const char *mp, const char *u, const char *mdp)
{
	return auth_source_autorisee(t, mp, u, mdp, strlen(mdp));
}

// ---------------------------------------------------------------------------------------------
// Échec de libcrypto, à la demande : EVP_DigestFinal_ex est défini ici, dans le programme d'essai
// (les modules du caster, liés dans le même programme, l'appellent donc), et passe la main à
// celui de libcrypto sauf au `echec_final`-ième appel. Celui de libcrypto est trouvé par dlopen et
// dlsym (POSIX) avec RTLD_NOLOAD (extension de la glibc, aussi dans les BSD : la bibliothèque
// déjà chargée, sans la charger une seconde fois). Si le remplacement n'a pas lieu (édition des
// liens différente), `appels_final` reste à 0 et essai_shacrypt_echec_libcrypto échoue en le
// disant.

static int echec_final; // 0 : jamais ; n : le n-ième appel échoue
static int appels_final;

int EVP_DigestFinal_ex(EVP_MD_CTX *ctx, unsigned char *md, unsigned int *s) // nodiscard: non, prototype de libcrypto
{
	static int (*vrai)(EVP_MD_CTX *, unsigned char *, unsigned int *);
	if (vrai == nullptr) {
		void *b = dlopen("libcrypto.so.3", RTLD_LAZY | RTLD_NOLOAD);
		const void *f = b != nullptr ? dlsym(b, "EVP_DigestFinal_ex") : nullptr;
		if (f == nullptr) {
			fprintf(stderr, "EVP_DigestFinal_ex de libcrypto.so.3 introuvable (dlopen, dlsym)\n");
			abort();
		}
		memcpy(&vrai, &f, sizeof vrai); // pointeur d'objet vers pointeur de fonction
	}
	appels_final++;
	if (echec_final != 0 && appels_final == echec_final) {
		return 0;
	}
	return vrai(ctx, md, s);
}

// ---------------------------------------------------------------------------------------------
// SHA-crypt

static void verifier_vecteur(const char *empreinte, const char *mdp, const char *fichier, int ligne)
{
	struct shacrypt e;
	bool lu = shacrypt_lire(empreinte, strlen(empreinte), &e, nullptr);
	harnais_verifier(lu, "empreinte lisible", fichier, ligne);
	if (!lu) {
		return;
	}
	char calcul[SHACRYPT_EMPREINTE_MAX + 1];
	bool ok = shacrypt_calculer(&e, mdp, strlen(mdp), calcul, sizeof calcul);
	harnais_verifier(ok, "calcul", fichier, ligne);
	if (ok) {
		harnais_verifier_chaines(calcul, empreinte, "empreinte recalculée", fichier, ligne);
	}
	harnais_verifier(shacrypt_verifier(&e, mdp, strlen(mdp)), "bon mot de passe accepté", fichier, ligne);
	harnais_verifier(!shacrypt_verifier(&e, "mauvais", 7), "mauvais mot de passe refusé", fichier, ligne);
}

#define VECTEUR(e, m) verifier_vecteur((e), (m), __FILE__, __LINE__)

static void essai_shacrypt_vecteurs(void)
{
	// Vecteur de la description publique de l'algorithme (SHA-256, 10 000 tours).
	VECTEUR("$5$rounds=10000$saltstringsaltst$3xv.VbSHBb41AL9AvLeujZkZRBAwqFMz2.opqey6IcA", "Hello world!");
	// Produits par « openssl passwd -5/-6 » et par la libcrypt du système (perl crypt), puis
	// vérifiés par le caster actuel au banc pour pw-5 et pw-6 (docs/contrats/auth.md).
	VECTEUR("$5$sel5$unXd9I0ALO4asryXYhN3GTNug6KHsH/Hgf4kqkQ0Mf3", "pw-5");
	VECTEUR("$6$sel6$c39BJCehn3GHFmrz.NZM46BXPXauZdCfa6SjR0iwGDjKfjLyrPPCeKurWpMDTtFqgDc.AbGhzrRlAg/JYadJ8.",
		"pw-6");
	VECTEUR("$6$saltsaltsaltsalt$HXHZKJ0g.uKZHDcR9YIeniE7EWRBrei5U2090m6ZyXxoHrCmrfz3uLl219xdRK/fN3ZsMvKWeXNx"
		"v7g0bQ10W.",
		"Hello world!");
	VECTEUR("$6$rounds=1000$abc$mgkiDAZTCqw/C.P.jJXpF/2NWwRTRBzr5jSoP5/2QyZPq9xiMSO7lt5mNVzlppuqeTiaubdjL"
		"F19p71OVyhVV/",
		"x y");
	VECTEUR("$6$rounds=1000$s$u6h1nDplZjxDo4zJTtL/gDw7SGioQGm.0uRtQXjSgB6lTpGGOfGi4A6UMV.7Q7d2K2ppsidkHUrit0FK"
		"UiAv71",
		"");
	VECTEUR("$5$saltstringsaltst$GJcDDr/LiUc9n4.lvpdc1ryQhVapvtYYB0IGJYN7hSA", "x");
	VECTEUR(EMPREINTE_BANC, "motdepasse-base2");
	// « rounds too low » de la description publique : la sortie canonique porte rounds=1000
	// (libxcrypt donne la même sortie depuis « rounds=1000 » et refuse « rounds=10 »).
	VECTEUR("$5$rounds=1000$roundstoolow$yfvwcWrQ8l/K0DAWyuPMDNHpIVlTQebY9l/gL972bIC",
		"the minimum number is still observed");
	// rounds=1400 (openssl passwd -6 et libxcrypt donnent la même empreinte).
	VECTEUR("$6$rounds=1400$sel1400$.GEhBHDK3H3eoDL3bP.V3Jzog8zlTOPFaQLIOK747eFDrzcFY9Qx2KUFo8tfdymoQaeuypPFA/Y"
		"X.FeZvn6mS1",
		"pw-1400");
	// Mot de passe de 300 octets (plus long que le condensé : chemins de répétition).
	char long_mdp[301];
	memset(long_mdp, 'a', 300);
	long_mdp[300] = '\0';
	VECTEUR("$6$rounds=1000$longpw$QYvabnMRwrpb3HYeiPW3i.vTHayWFZ3MMZesluIjXQBQHr4uCllMwuQ6sDB1FE04xYtf.e3LN95w"
		"6aDl8Ac8e0",
		long_mdp);
}

// Condensés de longueur valide (43 caractères pour $5$, 86 pour $6$) : chaque refus ci-dessous
// ne tient qu'à la règle qu'il vise (vérifié par mutation, voir la PR).
#define C43 "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
#define C86 "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"

static void refus_empreinte(const char *texte, const char *motif_attendu, const char *fichier, int ligne)
{
	struct shacrypt e;
	const char *motif = nullptr;
	bool lu = shacrypt_lire(texte, strlen(texte), &e, &motif);
	harnais_verifier(!lu, "empreinte refusée", fichier, ligne);
	if (!lu) {
		harnais_verifier(motif != nullptr && strstr(motif, motif_attendu) != nullptr, motif_attendu, fichier,
				 ligne);
	}
}

#define REFUS_EMPREINTE(t, m) refus_empreinte((t), (m), __FILE__, __LINE__)

// yescrypt et bcrypt par libxcrypt (accord du propriétaire du 28/11/2026). Vecteurs : $y$ et
// $2b$ de la sonde p7b (acceptés par le caster actuel avec pw-y et pw-b) ; « U*U » : vecteur
// bcrypt d'OpenBSD (identique en $2a$ et $2b$ pour un mot de passe court).
static void verifier_xcrypt(const char *empreinte, const char *mdp, const char *fichier, int ligne)
{
	struct shacrypt e;
	const char *motif = "";
	bool lu = shacrypt_lire(empreinte, strlen(empreinte), &e, &motif);
	harnais_verifier(lu, motif, fichier, ligne);
	if (!lu) {
		return;
	}
	unsigned long avant = shacrypt_nb_calculs();
	harnais_verifier(shacrypt_verifier(&e, mdp, strlen(mdp)), "bon mot de passe accepté", fichier, ligne);
	harnais_verifier(!shacrypt_verifier(&e, "mauvais", 7), "mauvais mot de passe refusé", fichier, ligne);
	harnais_verifier(shacrypt_nb_calculs() == avant + 2, "un calcul par vérification", fichier, ligne);
	// Même mot de passe plus un octet, ou un octet de moins : refusé.
	char plus[600];
	snprintf(plus, sizeof plus, "%sx", mdp);
	harnais_verifier(!shacrypt_verifier(&e, plus, strlen(plus)), "mot de passe + 1 octet refusé", fichier, ligne);
	if (mdp[0] != '\0') {
		harnais_verifier(!shacrypt_verifier(&e, mdp, strlen(mdp) - 1), "mot de passe - 1 octet refusé", fichier,
				 ligne);
	}
	// Octet nul dans le mot de passe : refusé sans calcul (crypt lit une chaîne C).
	char nul[8] = {'p', 'w', '-', 'b', '\0', 'x', 0, 0};
	harnais_verifier(!shacrypt_verifier(&e, nul, 6), "octet nul refusé", fichier, ligne);
}

#define VECTEUR_X(e, m) verifier_xcrypt((e), (m), __FILE__, __LINE__)

#define BC53 "abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhqlq"
#define YH43 "jN/9a1SA59btSBt1pSd0a28TzNrzR3no/oM9.BhlxTB"

static void essai_xcrypt(void)
{
	VECTEUR_X("$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$" YH43, "pw-y");
	VECTEUR_X("$2b$05$" BC53, "pw-b");
	VECTEUR_X("$2b$05$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW", "U*U");
	// bcrypt n'utilise que les 72 premiers octets du mot de passe (auth.md § 2) : 72 « a » et
	// 72 « a » suivis d'autre chose donnent la même empreinte (libxcrypt, perl crypt).
	char a72[80];
	memset(a72, 'a', sizeof a72);
	struct shacrypt e;
	VERIFIE(shacrypt_lire("$2b$04$abcdefghijklmnopqrstuuBzzIgyKkz7xMWYSzkIjUSnxEQFQ0WNe", 60, &e, nullptr));
	VERIFIE(shacrypt_verifier(&e, a72, 72));
	VERIFIE(shacrypt_verifier(&e, a72, 80));
	VERIFIE(!shacrypt_verifier(&e, a72, 71));
	VERIFIE(shacrypt_lire("$2b$05$" BC53, 60, &e, nullptr));
	VERIFIE_ENTIERS(e.algo, SHACRYPT_BCRYPT);
	VERIFIE_ENTIERS(e.tours, 5);
	char calcul[SHACRYPT_EMPREINTE_MAX + 1];
	VERIFIE(!shacrypt_calculer(&e, "pw-b", 4, calcul, sizeof calcul)); // calcul SHA seulement
	VERIFIE(shacrypt_lire("$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$" YH43, strlen("$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$" YH43), &e,
			      nullptr));
	VERIFIE_ENTIERS(e.algo, SHACRYPT_YESCRYPT);
	// Mot de passe de 511 octets admis ; 512 refusés sans calcul.
	char mdp[SHACRYPT_MOT_DE_PASSE_MAX + 2];
	memset(mdp, 'a', sizeof mdp);
	unsigned long avant = shacrypt_nb_calculs();
	VERIFIE(!shacrypt_verifier(&e, mdp, SHACRYPT_MOT_DE_PASSE_MAX + 1));
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), avant);
	VERIFIE(!shacrypt_verifier(&e, mdp, SHACRYPT_MOT_DE_PASSE_MAX));
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), avant + 1);
	// Bornes et formes (chaque refus ne tient qu'à sa règle : témoins admis juste à côté).
	VERIFIE(shacrypt_lire("$2b$04$" BC53, 60, &e, nullptr));
	VERIFIE(shacrypt_lire("$2b$11$" BC53, 60, &e, nullptr));
	REFUS_EMPREINTE("$2b$03$" BC53, "coût bcrypt");
	REFUS_EMPREINTE("$2b$12$" BC53, "coût bcrypt");
	REFUS_EMPREINTE("$2b$31$" BC53, "coût bcrypt");
	REFUS_EMPREINTE("$2b$5$" BC53 "a", "forme");
	REFUS_EMPREINTE("$2b$05$" BC53 "a", "forme");
	REFUS_EMPREINTE("$2b$05$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhql", "forme");
	REFUS_EMPREINTE("$2b$05$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhql!", "alphabet");
	REFUS_EMPREINTE("$2b$0a$" BC53, "forme");
	VERIFIE(shacrypt_lire("$y$jBT$PKvK4nLtlBLbx8AUhHXV1/$" YH43, strlen("$y$jBT$PKvK4nLtlBLbx8AUhHXV1/$" YH43), &e,
			      nullptr));
	VERIFIE(shacrypt_lire("$y$j9.$PKvK4nLtlBLbx8AUhHXV1/$" YH43, strlen("$y$j9.$PKvK4nLtlBLbx8AUhHXV1/$" YH43), &e,
			      nullptr));
	REFUS_EMPREINTE("$y$jCT$PKvK4nLtlBLbx8AUhHXV1/$" YH43, "coût yescrypt");
	REFUS_EMPREINTE("$y$j9U$PKvK4nLtlBLbx8AUhHXV1/$" YH43, "coût yescrypt");
	REFUS_EMPREINTE("$y$j9T5$PKvK4nLtlBLbx8AUhHXV1/$" YH43, "forme");
	REFUS_EMPREINTE("$y$k9T$PKvK4nLtlBLbx8AUhHXV1/$" YH43, "forme");
	REFUS_EMPREINTE("$y$j9T$$" YH43, "sel");
	REFUS_EMPREINTE("$y$j9T$PKvK4n!tlBLbx8AUhHXV1/$" YH43, "sel");
	REFUS_EMPREINTE("$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$" YH43 "A", "condensé");
	REFUS_EMPREINTE("$y$j9T$PKvK4nLtlBLbx8AUhHXV1/$jN/9a1SA59btSBt1pSd0a28TzNrzR3no/oM9.Bhlx!B", "condensé");
	REFUS_EMPREINTE("$y$j9T$PKvK4nLtlBLbx8AUhHXV1/" YH43, "sel");
	// N de rang 0 : incalculable, refusé au chargement (règle sans calcul).
	REFUS_EMPREINTE("$y$j.T$PKvK4nLtlBLbx8AUhHXV1/$" YH43, "coût yescrypt nul");
	// Sel que libxcrypt ne sait pas décoder : lu (pas de calcul au chargement), mais ne
	// correspond à aucun mot de passe (échec fermé à la vérification).
	static const char *const ILLISIBLES[] = {"$y$j9T$P$" YH43, "$y$j9T$PKvK4nLtlBLbx8AUhHXV1P$" YH43};
	for (size_t k = 0; k < 2; k++) {
		VERIFIE(shacrypt_lire(ILLISIBLES[k], strlen(ILLISIBLES[k]), &e, nullptr));
		VERIFIE(!shacrypt_verifier(&e, "pw-y", 4));
		VERIFIE(!shacrypt_verifier(&e, "", 0));
	}
	VERIFIE(shacrypt_lire("$y$j9T$PPPP$" YH43, strlen("$y$j9T$PPPP$" YH43), &e, nullptr));
}

static void essai_shacrypt_refus(void)
{
	// Témoins : mêmes formes, valeurs admises, lues.
	static const char *const ADMISES[] = {
		"$5$s$" C43, "$6$s$" C86, "$6$rounds=1000$s$" C86, "$5$rounds=100000$s$" C43,
		"$6$rounds=1400$s$" C86, "$6$saltsaltsaltsalt$" C86,
	};
	for (size_t k = 0; k < sizeof ADMISES / sizeof ADMISES[0]; k++) {
		struct shacrypt e;
		VERIFIE(shacrypt_lire(ADMISES[k], strlen(ADMISES[k]), &e, nullptr));
	}
	// Tours : sous le minimum (libxcrypt refuse : « *0 » pour rounds=10 et 999), au-dessus de la
	// borne de ce caster, vides, zéro en tête (libxcrypt refuse « rounds=01000 »), trop de chiffres.
	REFUS_EMPREINTE("$5$rounds=10$roundstoolow$" C43, "tours hors de");
	REFUS_EMPREINTE("$6$rounds=999$s$" C86, "tours hors de");
	REFUS_EMPREINTE("$6$rounds=100001$s$" C86, "tours hors de");
	REFUS_EMPREINTE("$6$rounds=999999999$s$" C86, "tours hors de");
	REFUS_EMPREINTE("$6$rounds=1234567890$s$" C86, "tours hors de");
	REFUS_EMPREINTE("$6$rounds=18446744073709556616$s$" C86, "tours hors de"); // 2^64 + 5000
	REFUS_EMPREINTE("$6$rounds=$s$" C86, "illisible");
	REFUS_EMPREINTE("$6$rounds=1000x$s$" C86, "illisible");
	REFUS_EMPREINTE("$6$rounds=01000$s$" C86, "zéro en tête");
	REFUS_EMPREINTE("$5$rounds=0$s$" C43, "zéro en tête");
	// Sel : vide, plus de 16 caractères.
	REFUS_EMPREINTE("$6$$" C86, "sel");
	REFUS_EMPREINTE("$6$saltsaltsaltsaltX$" C86, "sel");
	REFUS_EMPREINTE("$5$saltsaltsaltsaltX$" C43, "sel");
	// Condensé : longueur, alphabet.
	REFUS_EMPREINTE("$6$s$" C43, "longueur");
	REFUS_EMPREINTE("$5$s$" C86, "longueur");
	REFUS_EMPREINTE("$6$sel6$c39BJCehn3", "longueur");
	REFUS_EMPREINTE("$5$sel5$unXd9I0ALO4asryXYhN3GTNug6KHsH/Hgf4kqkQ0Mf!", "alphabet");
	// Autres types et formes.
	REFUS_EMPREINTE("$1$abcdefgh$gTBB34D1QYLhMpRY./qnp1", "attendue");
	REFUS_EMPREINTE("$2a$05$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW", "attendue");
	REFUS_EMPREINTE("$2y$05$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW", "attendue");
	REFUS_EMPREINTE("$gy$j9T$PKvK4nLtlBLbx8AUhHXV1/$jN/9a1SA59btSBt1pSd0a28TzNrzR3no/oM9.BhlxTB", "attendue");
	REFUS_EMPREINTE("", "attendue");
	REFUS_EMPREINTE("$6", "attendue");

	// Mot de passe : 511 octets admis (libxcrypt aussi), 512 refusés sans calcul (libxcrypt :
	// « *0 »).
	char mdp[SHACRYPT_MOT_DE_PASSE_MAX + 2];
	memset(mdp, 'a', sizeof mdp);
	mdp[511] = '\0';
	VECTEUR("$6$s$nCd5ZumfvnzYsAPSDDbuaZB/KxfUlgGFeRqIHdYj1/zeuH99s4fjYQSRT3rDJRBVXnL76aRFov3Cac046Epw9/", mdp);
	VECTEUR("$5$s$Sv3KYZL5OFSl2E2YyaXUFpkrXtxe7Jdn7gPhLx1dgT6", mdp);
	struct shacrypt e;
	VERIFIE(shacrypt_lire(EMPREINTE_BANC, strlen(EMPREINTE_BANC), &e, nullptr));
	char calcul[SHACRYPT_EMPREINTE_MAX + 1];
	VERIFIE(shacrypt_calculer(&e, mdp, 511, calcul, sizeof calcul));
	VERIFIE(!shacrypt_calculer(&e, mdp, 512, calcul, sizeof calcul));
	VERIFIE(!shacrypt_verifier(&e, mdp, 512));
}

// ---------------------------------------------------------------------------------------------
// Fichiers réels

static void essai_banc(void)
{
	struct table_auth t;
	VERIFIE(charger(BANC "source.auth", &t));
	VERIFIE_ENTIERS(t.nb, 6);
	VERIFIE_ENTIERS(t.avertissements.nb, 0);
	const struct auth_entree *e = auth_chercher(&t, "BASE2");
	VERIFIE(e != nullptr && e->forme == AUTH_EMPREINTE && strcmp(e->utilisateur, "base2") == 0);
	e = auth_chercher(&t, "BASE1");
	VERIFIE(e != nullptr && e->forme == AUTH_CLAIR && e->numero == 2);
	// Ce que l'actuel a fait au banc (04-authentification, 02-sources-clients).
	VERIFIE(source_ok(&t, "BASE1", nullptr, "motdepasse-base1"));  // SOURCE v1 : pas d'utilisateur
	VERIFIE(!source_ok(&t, "BASE1", nullptr, "mauvais"));          // « ERROR - Bad Password »
	VERIFIE(!source_ok(&t, "INCONNU", nullptr, "motdepasse-base1")); // absent : refusé
	VERIFIE(source_ok(&t, "BASE2", "base2", "motdepasse-base2"));  // empreinte, bon mot de passe
	VERIFIE(!source_ok(&t, "BASE2", "base2", "mauvais"));          // 401
	VERIFIE(!source_ok(&t, "BASE3", "base1", "motdepasse-base3")); // mauvais utilisateur : 401
	VERIFIE(source_ok(&t, "BASE3", "base3", "motdepasse-base3"));
	VERIFIE(!source_ok(&t, "BASE3", "base3", ""));
	auth_liberer(&t);

	VERIFIE(charger(BANC "source-recharge.auth", &t));
	VERIFIE_ENTIERS(t.nb, 4);
	VERIFIE(source_ok(&t, "BASE1", nullptr, "nouveau-base1"));
	VERIFIE(!source_ok(&t, "BASE1", nullptr, "motdepasse-base1"));
	VERIFIE(!source_ok(&t, "BASE3", nullptr, "motdepasse-base3"));
	VERIFIE(source_ok(&t, "BASE4", nullptr, "motdepasse-base4"));
	auth_liberer(&t);

	VERIFIE(charger(BANC "host.auth", &t));
	VERIFIE_ENTIERS(t.nb, 0);
	auth_liberer(&t);
}

// Jeux fabriqués pour ce dépôt (mots de passe factices) : espaces et « # » gardés dans le mot de
// passe, empreinte $6$, compte d'administration, joker « * », fins de ligne CRLF, fichier fait de
// commentaires seulement, fichier vide, host.auth d'un hôte amont.
static void essai_fabriquees(void)
{
	struct table_auth t;
	VERIFIE(charger(FAB "comptes-sources.auth", &t));
	VERIFIE_ENTIERS(t.nb, 5);
	VERIFIE(source_ok(&t, "LYON1", "lyon", "mdp-essai-lyon1"));
	VERIFIE(source_ok(&t, "LYON1", nullptr, "mdp-essai-lyon1")); // SOURCE v1 : pas d'utilisateur
	VERIFIE(!source_ok(&t, "LYON1", "Lyon", "mdp-essai-lyon1")); // casse de l'utilisateur comprise
	VERIFIE(source_ok(&t, "GRE2", "gre", " mdp essai avec espaces ")); // espaces gardés
	VERIFIE(!source_ok(&t, "GRE2", "gre", "mdp essai avec espaces"));
	VERIFIE(source_ok(&t, "VIENN", "vienne", "mdp-essai # pas un commentaire"));
	VERIFIE(!source_ok(&t, "VIENN", "vienne", "mdp-essai"));
	VERIFIE(source_ok(&t, "SSRX", "ssr", "mdp-essai-ssrx")); // empreinte $6$
	VERIFIE(!source_ok(&t, "SSRX", "ssr", "mdp-essai-ssry"));
	VERIFIE(source_ok(&t, "gestion", "gestion", "mdp-essai-admin"));
	VERIFIE(!source_ok(&t, "INCONNU", "lyon", "mdp-essai-lyon1")); // ni entrée ni joker
	VERIFIE(auth_chercher(&t, "*") == nullptr);
	auth_liberer(&t);

	VERIFIE(charger(FAB "comptes-joker.auth", &t)); // fins de ligne CRLF
	VERIFIE_ENTIERS(t.nb, 6);
	VERIFIE(auth_chercher(&t, "*") != nullptr);
	VERIFIE(source_ok(&t, "NOUV1", "joker", "mdp-essai-joker"));
	VERIFIE(source_ok(&t, "NOUV1", "quelconque", "mdp-essai-joker")); // l'actuel ne vérifie pas l'utilisateur
	VERIFIE(!source_ok(&t, "NOUV1", "joker", "mdp-essai-joker\r")); // le \r de la fin de ligne est retiré
	VERIFIE(source_ok(&t, "BASE7", "b7", "mdp-essai-b7"));
	VERIFIE(!source_ok(&t, "BASE7", "joker", "mdp-essai-joker")); // l'entrée BASE7 décide seule
	auth_liberer(&t);

	VERIFIE(charger(FAB "comptes-commentaires.auth", &t));
	VERIFIE_ENTIERS(t.nb, 0); // commentaires et lignes vides seulement
	auth_liberer(&t);
	VERIFIE(charger(FAB "comptes-vide.auth", &t));
	VERIFIE_ENTIERS(t.nb, 0); // fichier de 0 octet
	auth_liberer(&t);

	VERIFIE(charger(FAB "comptes-hotes.auth", &t));
	VERIFIE_ENTIERS(t.nb, 2);
	const struct auth_entree *e = auth_chercher(&t, "amont.invalid");
	VERIFIE(e != nullptr && strcmp(e->utilisateur, "relais") == 0 &&
		auth_mot_de_passe_correct(e, "mdp-essai-relais", 16));
	e = auth_chercher(&t, "127.0.0.1");
	VERIFIE(e != nullptr && strcmp(e->utilisateur, "local") == 0 &&
		auth_mot_de_passe_correct(e, "mdp-essai-local", 15) &&
		!auth_mot_de_passe_correct(e, "mdp-essai-relais", 16));
	auth_liberer(&t);
}

// ---------------------------------------------------------------------------------------------
// Règles observées sur l'actuel (docs/contrats/auth.md, sonde p7b)

[[nodiscard]] static bool lire(const char *texte, struct table_auth *t)
{
	struct erreur err;
	bool ok = auth_lire_texte(texte, strlen(texte), t, &err);
	if (!ok) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
	}
	return ok;
}

static void essai_regles(void)
{
	struct table_auth t;
	// Rien n'est retiré du mot de passe : espaces, tabulation, « # » ; seul le « \r » final l'est.
	VERIFIE(lire("M1:u: avec espace \nM2:u:pwcrlf\r\nM3:u:\tpwtab\nM4:u:pw # c\n", &t));
	VERIFIE(source_ok(&t, "M1", "u", " avec espace "));
	VERIFIE(!source_ok(&t, "M1", "u", "avec espace"));
	VERIFIE(source_ok(&t, "M2", "u", "pwcrlf"));
	VERIFIE(!source_ok(&t, "M2", "u", "pwcrlf\r"));
	VERIFIE(source_ok(&t, "M3", "u", "\tpwtab"));
	VERIFIE(!source_ok(&t, "M3", "u", "pwtab"));
	VERIFIE(source_ok(&t, "M4", "u", "pw # c"));
	VERIFIE(!source_ok(&t, "M4", "u", "pw"));
	VERIFIE(!source_ok(&t, "M4", "U", "pw # c")); // utilisateur : casse comprise
	auth_liberer(&t);

	// Doublons : la première ligne décide, quel que soit l'utilisateur.
	VERIFIE(lire("M:u:premier\nM:u:second\nN:u1:p1\nN:u2:p2\n", &t));
	VERIFIE(source_ok(&t, "M", "u", "premier"));
	VERIFIE(!source_ok(&t, "M", "u", "second"));
	VERIFIE(source_ok(&t, "N", "u1", "p1"));
	VERIFIE(!source_ok(&t, "N", "u2", "p2"));
	auth_liberer(&t);

	// Champs vides admis (comme l'actuel) ; mot de passe vide signalé.
	VERIFIE(lire("M::pw\nV:u:\n", &t));
	VERIFIE(source_ok(&t, "M", "", "pw"));
	VERIFIE(source_ok(&t, "V", "u", ""));
	VERIFIE_ENTIERS(t.avertissements.nb, 1);
	if (t.avertissements.nb == 1) {
		VERIFIE_CHAINES(t.avertissements.textes[0], "ligne 2 : mot de passe vide");
	}
	auth_liberer(&t);

	// Plus de 64 avertissements : le dernier dit que les autres sont omis.
	char beaucoup[100 * 12 + 1];
	size_t p = 0;
	for (int k = 0; k < 100; k++) {
		p += (size_t)snprintf(beaucoup + p, sizeof beaucoup - p, "M%03d:u:\n", k);
	}
	VERIFIE(lire(beaucoup, &t));
	VERIFIE_ENTIERS(t.nb, 100);
	VERIFIE_ENTIERS(t.avertissements.nb, AVERTISSEMENTS_MAX);
	VERIFIE_CHAINES(t.avertissements.textes[AVERTISSEMENTS_MAX - 1], "autres avertissements omis");
	auth_liberer(&t);

	// « $ » : empreinte seulement avec au moins deux autres « $ » ; sinon clair.
	VERIFIE(lire("A:u:$abc\nB:u:$a$b\nD:u:abStFOg0yD5LU\n", &t));
	VERIFIE(source_ok(&t, "A", "u", "$abc"));
	VERIFIE(source_ok(&t, "B", "u", "$a$b"));
	VERIFIE(source_ok(&t, "D", "u", "abStFOg0yD5LU")); // forme DES : lue comme un clair, comme l'actuel
	auth_liberer(&t);

	// Joker et ligne sans fin, fichier vide, commentaires.
	VERIFIE(lire("# c\n\n*:j:pwj\nFIN:u:pw", &t));
	VERIFIE(source_ok(&t, "X", "x", "pwj"));
	VERIFIE(source_ok(&t, "X", nullptr, "pwj"));
	VERIFIE(!source_ok(&t, "X", "j", "faux"));
	VERIFIE(source_ok(&t, "FIN", "u", "pw"));
	auth_liberer(&t);
	VERIFIE(lire("", &t));
	VERIFIE(t.nb == 0 && !source_ok(&t, "M", "u", ""));
	auth_liberer(&t);
}

static void refuse_n(const char *texte, size_t taille, unsigned long ligne, const char *fragment,
		     const char *fichier, int ligne_source)
{
	struct table_auth t;
	struct erreur err;
	bool ok = auth_lire_texte(texte, taille, &t, &err);
	harnais_verifier(!ok, "fichier refusé", fichier, ligne_source);
	if (ok) {
		auth_liberer(&t);
		return;
	}
	harnais_verifier_entiers((long long)err.ligne, (long long)ligne, "ligne de l'erreur", fichier, ligne_source);
	bool trouve = strstr(err.texte, fragment) != nullptr;
	harnais_verifier(trouve, fragment, fichier, ligne_source);
	if (!trouve) {
		fprintf(stderr, "    message : %s\n", err.texte);
	}
	harnais_verifier(strstr(err.texte, "SECRET") == nullptr && strstr(err.texte, "pa:ss") == nullptr,
			 "aucun mot de passe dans le message", fichier, ligne_source);
	harnais_verifier(t.entrees == nullptr && t.nb == 0, "table vide après échec", fichier, ligne_source);
}

#define REFUSE(t, ligne, fragment) refuse_n((t), strlen(t), (ligne), (fragment), __FILE__, __LINE__)

static void essai_refus(void)
{
	// Comme l'actuel (« Invalid line N in source.auth ») : nombre de champs autre que 3.
	REFUSE("admin:admin:x\nM:u:pa:ss\n", 2, "4 champ(s) séparés par « : » au lieu de 3");
	REFUSE("M:SECRET\n", 1, "2 champ(s)");
	REFUSE("SECRET\n", 1, "1 champ(s)");
	REFUSE("  # commentaire indenté\n", 1, "1 champ(s)");
	// Refus propres à ce caster (écarts voulus) : empreinte inutilisable, clé vide, contrôle.
	REFUSE("M:u:$2b$12$abcdefghijklmnopqrstuukx6.AeIK8iuSU9vZQvGPrfGY9JWhqlq\n", 1,
	       "empreinte $2b$ refusée : coût bcrypt hors de 04 à 11");
	REFUSE("M:u:$y$jCT$PKvK4nLtlBLbx8AUhHXV1/$jN/9a1SA59btSBt1pSd0a28TzNrzR3no/oM9.BhlxTB\n", 1,
	       "empreinte $y$ refusée : coût yescrypt");
	REFUSE("M:u:$1$abcdefgh$gTBB34D1QYLhMpRY./qnp1\n", 1, "type non pris en charge");
	REFUSE("M:u:$a$b$c\n", 1, "type non pris en charge");
	REFUSE("M:u:$6$sel6$c39BJCehn3\n", 1, "empreinte $6$ refusée : condensé de longueur invalide");
	REFUSE("M:u:$5$rounds=10$s$" C43 "\n", 1, "empreinte $5$ refusée : tours hors de 1000 à 100000");
	REFUSE("M:u:$6$rounds=200000$s$" C86 "\n", 1, "empreinte $6$ refusée : tours hors de 1000 à 100000");
	REFUSE("M:u:$6$rounds=05000$s$" C86 "\n", 1, "zéro en tête");
	REFUSE(":u:SECRET\n", 1, "champ 1");
	REFUSE("M:u:SE\x01" "CRET\n", 1, "caractère de contrôle");
	static const char NUL[] = "M:u:SE\0CRET\n";
	refuse_n(NUL, sizeof NUL - 1, 1, "caractère de contrôle (code 0)", __FILE__, __LINE__);
	size_t n = AUTH_LIGNE_MAX + 6;
	char *t = malloc(n + 1);
	if (t != nullptr) {
		memset(t, 'p', n);
		memcpy(t, "M:u:", 4);
		t[n] = '\0';
		REFUSE(t, 1, "ligne trop longue");
		free(t);
	}
	struct table_auth tab;
	struct erreur err;
	VERIFIE(!auth_lire_texte("", (size_t)AUTH_TAILLE_MAX + 1, &tab, &err));
	VERIFIE(!auth_lire_fichier("tests/donnees/absent.auth", &tab, &err));
	VERIFIE(strstr(err.texte, "impossible d'ouvrir") != nullptr);
}

// Une étape de libcrypto qui échoue (1er à 5e condensé : B, A, DP, DS, premier tour) : le calcul
// échoue, la vérification refuse, et aucun octet non écrit n'est lu entre-temps (valgrind et
// MSan le verraient : boucle sur 16 + A[0] avec A non écrit, relevé par scan-build).
static void essai_shacrypt_echec_libcrypto(void)
{
	const char *empreinte = "$5$saltstringsaltst$GJcDDr/LiUc9n4.lvpdc1ryQhVapvtYYB0IGJYN7hSA"; // « x »
	struct shacrypt e;
	VERIFIE(shacrypt_lire(empreinte, strlen(empreinte), &e, nullptr));
	char calcul[SHACRYPT_EMPREINTE_MAX + 1];
	// Le remplacement de EVP_DigestFinal_ex a bien lieu : sinon cet essai ne prouverait rien.
	appels_final = 0;
	echec_final = 0;
	VERIFIE(shacrypt_calculer(&e, "x", 1, calcul, sizeof calcul));
	harnais_verifier(appels_final >= 5, "EVP_DigestFinal_ex de l'essai appelé (au moins 5 fois) par le calcul",
			 __FILE__, __LINE__);
	for (int n = 1; n <= 5; n++) {
		appels_final = 0;
		echec_final = n;
		VERIFIE(!shacrypt_calculer(&e, "x", 1, calcul, sizeof calcul));
		VERIFIE(appels_final == n); // arrêt au premier échec
		appels_final = 0;
		VERIFIE(!shacrypt_verifier(&e, "x", 1));
	}
	echec_final = 0;
	VERIFIE(shacrypt_calculer(&e, "x", 1, calcul, sizeof calcul));
	VERIFIE_CHAINES(calcul, empreinte);
}

// Compte d'administration (src/ntrip/admin.c) : juste seulement avec la clé, l'utilisateur et le
// mot de passe ; un calcul d'empreinte que la clé existe ou non (relecture du 03/12/2026 : sans
// compte d'administration, aucun calcul n'avait lieu et la durée de la réponse le disait).
static void essai_compte(void)
{
#define E5 "$5$sel5$unXd9I0ALO4asryXYhN3GTNug6KHsH/Hgf4kqkQ0Mf3"                  // « pw-5 »
#define E5R "$5$rounds=10000$saltstringsaltst$3xv.VbSHBb41AL9AvLeujZkZRBAwqFMz2.opqey6IcA" // « Hello world! »
	struct table_auth t;
	VERIFIE(lire("BASE1:b:pw-clair\nadmin:chef:" E5R "\nBASE2:b:" E5 "\nBASE3:b:" E5 "\nadmin:autre:x\nBASE4:b:" E5 "\n", &t));
	VERIFIE_ENTIERS(t.factice, 2); // $5$ à 5 000 tours : trois entrées, la forme la plus répandue
	static const char BON[] = "Hello world!";
	struct {
		const char *cle;
		const char *utilisateur;
		const char *mdp;
		size_t lm;
		bool attendu;
	} cas[] = {
#define CAS(c, u, m, a) {(c), (u), (m), sizeof(m) - 1, (a)}
		CAS("admin", "chef", "Hello world!", true),
		CAS("admin", "intrus", "Hello world!", false), // bon mot de passe, mauvais utilisateur
		CAS("admin", "chef", "faux", false),
		CAS("admin", "autre", "x", false),             // doublon : la première ligne compte
		CAS("absent", "chef", "Hello world!", false),  // pas de compte : calcul factice quand même
		CAS("absent", "b", "pw-5", false),             // même le mot de passe de l'entrée factice est refusé
		CAS("BASE1", "b", "pw-clair", true),
#undef CAS
	};
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		unsigned long avant = shacrypt_nb_calculs();
		bool r = auth_compte_correct(&t, cas[k].cle, cas[k].utilisateur, cas[k].mdp, cas[k].lm);
		VERIFIE(r == cas[k].attendu);
		// Une empreinte : un calcul et un seul, que la clé existe ou non (BASE1 est en clair).
		VERIFIE_ENTIERS(shacrypt_nb_calculs() - avant, strcmp(cas[k].cle, "BASE1") == 0 ? 0 : 1);
	}
	VERIFIE(!auth_compte_correct(&t, nullptr, "chef", BON, sizeof BON - 1));
	VERIFIE(!auth_compte_correct(&t, "admin", nullptr, BON, sizeof BON - 1));
	auth_liberer(&t);
	// Clairs en majorité : l'entrée factice est en clair (comparaison sans calcul d'empreinte).
	VERIFIE(lire("A:u:un\nB:u:deux\nC:u:" E5 "\n", &t));
	VERIFIE_ENTIERS(t.factice, 0);
	unsigned long avant = shacrypt_nb_calculs();
	VERIFIE(!auth_compte_correct(&t, "admin", "u", "un", 2));
	VERIFIE_ENTIERS(shacrypt_nb_calculs(), avant);
	auth_liberer(&t);
	// Table vide : rien à deviner, aucun calcul.
	VERIFIE(lire("# rien\n", &t));
	VERIFIE(!auth_compte_correct(&t, "admin", "chef", BON, sizeof BON - 1));
	auth_liberer(&t);
#undef E5
#undef E5R
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_compte);
	ESSAI(essai_shacrypt_echec_libcrypto);
	ESSAI(essai_shacrypt_vecteurs);
	ESSAI(essai_shacrypt_refus);
	ESSAI(essai_xcrypt);
	ESSAI(essai_banc);
	ESSAI(essai_fabriquees);
	ESSAI(essai_regles);
	ESSAI(essai_refus);
	return harnais_bilan();
}
