/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Comptes des rovers (src/rovers_comptes.c, propre au hub C) : identifiants et mots de passe
 * admis, empreinte SHA-512 crypt (vecteurs publics de crypt(3) et vecteur du caster C23),
 * mot de passe tiré au sort, fichier rover.auth rendu (ouvert par défaut, bases réservées, tout
 * réservé, comptes refusés). Argument facultatif : la migration, pour vérifier que ses contraintes
 * suivent les bornes du code.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <crypt.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include "buf.h"
#include "castercfg.h"
#include "rovers_comptes.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool nom(const char *s)
{
	return mh_rc_nom_ok(s, strlen(s));
}

static bool mdp(const char *s)
{
	return mh_rc_mdp_ok(s, strlen(s));
}

static bool rendu(const mh_rc_compte *v, size_t n, const char *const *r, size_t nr, bool tout, const char *attendu,
		  size_t sautes_attendus)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	size_t sautes = 99;
	mh_rc_rendre(v, n, r, nr, tout, &b, &sautes);
	static const char TETE[] = "# Comptes des rovers, produits par le Hub de RTK Community : ne pas éditer\n"
				   "# (back-office : Rovers > Comptes NTRIP).\n";
	bool ok = !mh_buf_failed(&b) && b.len == strlen(TETE) + strlen(attendu) && !memcmp(b.data, TETE, strlen(TETE)) &&
		  !memcmp(b.data + strlen(TETE), attendu, strlen(attendu)) && sautes == sautes_attendus;
	if (!ok)
		fprintf(stderr, "rendu :\n%.*s\n(sautés : %zu)\n", (int)b.len, b.data ? b.data : "", sautes);
	mh_buf_free(&b);
	return ok;
}

#define H_ALICE "$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1"

/* mh_sha512_crypt (castercfg.c, partagé par source.auth et rover.auth) contre l'implémentation de
 * référence du système (libxcrypt, crypt(3)) : mots de passe et sels tirés au hasard, 5000 tours
 * (source.auth, comme le Rust) et 20000 (rover.auth). Puis mh_auth_secret : son empreinte est celle
 * de crypt(3) pour le même sel. Rend le nombre de désaccords. */
static int contre_crypt3(int n)
{
	static const char A[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	int ko = 0;
	struct crypt_data *cd = calloc(1, sizeof *cd);
	if (!cd)
		return 1;
	for (int k = 0; k < n; k++) {
		unsigned char r[128];
		if (RAND_bytes(r, sizeof r) != 1) {
			ko++;
			break;
		}
		size_t pl = r[0] % 72, sl = 1 + r[1] % 16;
		char pw[80], salt[17], reglage[64], h[87];
		for (size_t i = 0; i < pl; i++)
			pw[i] = A[r[2 + i] & 63];
		pw[pl] = 0;
		for (size_t i = 0; i < sl; i++)
			salt[i] = A[r[100 + i] & 63];
		salt[sl] = 0;
		unsigned tours = (k & 1) ? 20000u : 5000u;
		if (tours == 5000u)
			snprintf(reglage, sizeof reglage, "$6$%s$", salt);
		else
			snprintf(reglage, sizeof reglage, "$6$rounds=%u$%s$", tours, salt);
		const char *ref = crypt_r(pw, reglage, cd);
		const char *fin = ref ? strrchr(ref, '$') : nullptr;
		if (!fin || mh_sha512_crypt((const unsigned char *)pw, pl, (const unsigned char *)salt, sl, tours, h) != 0 ||
		    strcmp(fin + 1, h) != 0) {
			ko++;
			continue;
		}
		if (pl == 0 || tours != 5000u)
			continue;
		mh_buf out;
		mh_buf_init(&out, 0);
		mh_auth_secret(true, "cle-essai", "base-essai", pw, &out);
		const char *o = out.data ? out.data : "";
		const char *d = strrchr(o, '$');
		if (strncmp(o, "$6$", 3) != 0 || !d || (size_t)(d - o) != 3 + 16) {
			ko++;
		} else {
			snprintf(reglage, sizeof reglage, "$6$%.16s$", o + 3);
			ref = crypt_r(pw, reglage, cd);
			if (!ref || strcmp(ref, o) != 0)
				ko++;
		}
		mh_buf_free(&out);
	}
	free(cd);
	return ko;
}

int main(int argc, char **argv)
{
	/* Identifiants. */
	CHECK(nom("alice"));
	CHECK(nom("geometre.dupont-2@cabinet+rtk"));
	CHECK(nom("a"));
	CHECK(nom("0123456789012345678901234567890123456789012345678901234567890123")); /* 64 */
	CHECK(!nom("01234567890123456789012345678901234567890123456789012345678901234")); /* 65 */
	CHECK(!nom(""));
	CHECK(!nom("ali ce"));
	CHECK(!nom("ali:ce"));
	CHECK(!nom("alice\n"));
	CHECK(!nom("élise"));
	CHECK(!nom("a,b"));
	CHECK(!nom("a*"));
	CHECK(!mh_rc_nom_ok("ab\0c", 4));
	/* Mots de passe. */
	CHECK(mdp("12345678"));
	CHECK(mdp("mot de passe: avec espaces et « : »"));
	CHECK(!mdp("1234567"));
	CHECK(!mdp("12345678\t"));
	CHECK(!mdp("1234\x7f" "5678"));
	CHECK(!mh_rc_mdp_ok("1234\0" "5678", 9));
	char long_[MH_RC_MDP_MAX + 2];
	memset(long_, 'x', sizeof long_);
	CHECK(mh_rc_mdp_ok(long_, MH_RC_MDP_MAX));
	CHECK(!mh_rc_mdp_ok(long_, MH_RC_MDP_MAX + 1));

	/* Compte de service : empreinte stable (sel tiré de l'identifiant), celle de crypt(3) pour ce
	 * sel, vérifiable ; mot de passe trop court ou invalide refusé. */
	{
		static const char PW[] = "Zt4x9QpLm2Rk7Wv3Hs8Nd5Fb1Gc6Jy0A";
		char e1[MH_RC_EMPREINTE_MAX], e2[MH_RC_EMPREINTE_MAX];
		CHECK(mh_rc_empreinte_service(MH_RC_SERVICE, PW, strlen(PW), e1) == 0);
		CHECK(mh_rc_empreinte_service(MH_RC_SERVICE, PW, strlen(PW), e2) == 0);
		CHECK(!strcmp(e1, e2));
		CHECK(mh_rc_empreinte_ok(e1, strlen(e1)));
		CHECK(mh_rc_verifier(PW, strlen(PW), e1));
		CHECK(!mh_rc_verifier("Zt4x9QpLm2Rk7Wv3Hs8Nd5Fb1Gc6Jy0B", strlen(PW), e1));
		static const char A[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
		unsigned char m[64], d[SHA256_DIGEST_LENGTH];
		static const char T[] = "rtkc-hub rover.auth service";
		memcpy(m, T, sizeof T);
		memcpy(m + sizeof T, MH_RC_SERVICE, strlen(MH_RC_SERVICE));
		CHECK(SHA256(m, sizeof T + strlen(MH_RC_SERVICE), d) != nullptr);
		char reglage[40] = "$6$rounds=20000$";
		for (int i = 0; i < 16; i++)
			reglage[16 + i] = A[d[i] & 63];
		reglage[32] = 0;
		struct crypt_data *cd = calloc(1, sizeof *cd);
		const char *ref = cd ? crypt_r(PW, reglage, cd) : nullptr;
		CHECK(ref && !strcmp(ref, e1));
		free(cd);
		/* Autre identifiant : autre sel. */
		CHECK(mh_rc_empreinte_service("autre", PW, strlen(PW), e2) == 0 && strcmp(e1, e2) != 0);
		CHECK(mh_rc_empreinte_service(MH_RC_SERVICE, "court-de-19-octets.", 19, e2) == -1);
		CHECK(mh_rc_empreinte_service(MH_RC_SERVICE, "vingt-caracteres-ok!", 20, e2) == 0);
		CHECK(mh_rc_empreinte_service(MH_RC_SERVICE, "vingt-caracteres\tok!", 20, e2) == -1);
		CHECK(mh_rc_empreinte_service("a:b", PW, strlen(PW), e2) == -1);
		CHECK(mh_rc_empreinte_service(nullptr, PW, strlen(PW), e2) == -1);
		/* Rendu : ligne du service après les comptes, tous les points, sans limite. */
		mh_rc_compte sv[1] = {{.nom = MH_RC_SERVICE, .empreinte = e1, .sessions = -1, .tous = true}};
		mh_buf b;
		mh_buf_init(&b, 0);
		const char *res[1] = {"BASE1"};
		mh_rc_rendre(sv, 1, res, 1, false, &b, nullptr);
		char attendu[256];
		snprintf(attendu, sizeof attendu, "group:reservees:BASE1\npublic:*,!@reservees\nuser:hub-services:%s:-1:*\n", e1);
		CHECK(!mh_buf_failed(&b) && b.len >= strlen(attendu) &&
		      !strcmp(b.data + b.len - strlen(attendu), attendu));
		mh_buf_free(&b);
	}

	/* Longue réservation : lignes sous la borne du caster, chaque nom une fois, tous les groupes exclus. */
	{
		static char noms[600][101];
		static const char *res[600];
		for (int i = 0; i < 600; i++) {
			snprintf(noms[i], sizeof noms[i], "B%0*d", 10 + i % 90, i);
			res[i] = noms[i];
		}
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_rc_rendre(nullptr, 0, res, 600, false, &b, nullptr);
		size_t lus = 0, listes = 0, exclus = 0;
		for (char *l = b.data; l && *l;) {
			char *fin = strchr(l, '\n');
			CHECK(fin && fin - l < 8191);
			if (!fin)
				break;
			*fin = 0;
			if (!strncmp(l, "group:reservees", 15)) {
				char groupe[64];
				listes++;
				snprintf(groupe, sizeof groupe, listes > 1 ? "group:reservees%zu:" : "group:reservees:", listes);
				CHECK(!strncmp(l, groupe, strlen(groupe)));
				char *suite = nullptr;
				for (char *m = strtok_r(strchr(l + 6, ':') + 1, ",", &suite); m; m = strtok_r(nullptr, ",", &suite), lus++)
					CHECK(lus < 600 && !strcmp(m, noms[lus]));
			} else if (!strncmp(l, "public:*,", 9)) {
				for (char *m = strstr(l, "!@reservees"); m; m = strstr(m + 1, "!@reservees"))
					exclus++;
			}
			l = fin + 1;
		}
		CHECK(lus == 600 && listes > 1 && exclus == listes);
		mh_buf_free(&b);
	}

	/* Vecteurs publics de SHA-512 crypt (U. Drepper, spécification de crypt(3)). */
	CHECK(mh_rc_verifier("Hello world!", 12,
			     "$6$rounds=10000$saltstringsaltst$OW1/O6BYHV6BcXZu8QVeXbDWra3Oeqh0sbHbbMCVNSnCM/UrjmM0Dp8vOuZeHBy/YTBmSK6H9qs/y3RnOaw5v."));
	CHECK(mh_rc_verifier("This is just a test", 19,
			     "$6$rounds=5000$toolongsaltstrin$lQ8jolhgVRVhY4b5pZKaysCLi0QBxGoNeKQzQ3glMhwllF7oGDZxUhx1yxdYcz/e1JSbq3y6JMxxl8audkUEm0"));
	CHECK(!mh_rc_verifier("Hello world?", 12,
			      "$6$rounds=10000$saltstringsaltst$OW1/O6BYHV6BcXZu8QVeXbDWra3Oeqh0sbHbbMCVNSnCM/UrjmM0Dp8vOuZeHBy/YTBmSK6H9qs/y3RnOaw5v."));
	/* Vecteur des essais du caster C23 (mot de passe d'essai factice) : même calcul des deux côtés. */
	CHECK(mh_rc_verifier("mdp-rover-alice", 15, H_ALICE));
	CHECK(!mh_rc_verifier("mdp-rover-alicE", 15, H_ALICE));
	CHECK(mh_rc_empreinte_ok(H_ALICE, strlen(H_ALICE)));
	/* Formes refusées : sans « rounds= », tours hors bornes, sel trop long, longueur fausse, $5$. */
	CHECK(!mh_rc_empreinte_ok("$6$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1", 97));
	static const char *const FAUX[] = {
	    "$6$rounds=999$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "$6$rounds=100001$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "$6$rounds=020000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "$6$rounds=20000$selaliceselalice1$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "$6$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp",
	    "$6$rounds=20000$sel:lice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "$6$rounds=20000$$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "$5$rounds=20000$selalice$eMVeWTDaU69pW/2xZP9XUEB.gC12XTJCbIgw6/z3PIANO9w2i8izUZEpgpBRRLLZHKuceYj2qpfgrXr92wILp1",
	    "mdp-rover-alice",
	    "",
	};
	for (size_t i = 0; i < sizeof FAUX / sizeof *FAUX; i++) {
		CHECK(!mh_rc_empreinte_ok(FAUX[i], strlen(FAUX[i])));
		CHECK(!mh_rc_verifier("mdp-rover-alice", 15, FAUX[i]));
	}
	/* Empreinte écrite : forme admise, vérifiée, sel différent à chaque fois. */
	char e1[MH_RC_EMPREINTE_MAX], e2[MH_RC_EMPREINTE_MAX];
	CHECK(mh_rc_empreinte("un mot de passe", 15, e1) == 0);
	CHECK(mh_rc_empreinte("un mot de passe", 15, e2) == 0);
	CHECK(!strncmp(e1, "$6$rounds=20000$", 16) && strlen(e1) == 16 + 16 + 1 + 86);
	CHECK(mh_rc_empreinte_ok(e1, strlen(e1)));
	CHECK(mh_rc_verifier("un mot de passe", 15, e1));
	CHECK(!mh_rc_verifier("un mot de passE", 15, e1));
	CHECK(strcmp(e1, e2) != 0);
	/* Tirage : 20 caractères de l'alphabet sans ambiguïté, admis comme mot de passe. */
	char g1[MH_RC_MDP_GENERE + 1], g2[MH_RC_MDP_GENERE + 1];
	CHECK(mh_rc_generer(g1) == 0 && mh_rc_generer(g2) == 0);
	CHECK(strlen(g1) == MH_RC_MDP_GENERE && mdp(g1) && strcmp(g1, g2) != 0);
	CHECK(strpbrk(g1, "01lIO") == nullptr);

	/* Rendu : par défaut, accès ouvert (Centipède) : « public:* » seul. */
	CHECK(rendu(nullptr, 0, nullptr, 0, false, "public:*\n", 0));
	/* Bases réservées : groupe « reservees », exception dans la ligne public. */
	static const char *const RES[] = {"BASE7", "BASE8"};
	CHECK(rendu(nullptr, 0, RES, 2, false, "group:reservees:BASE7,BASE8\npublic:*,!@reservees\n", 0));
	/* Tout le réseau réservé : aucune ligne public. */
	CHECK(rendu(nullptr, 0, RES, 2, true, "# Tout le réseau est réservé aux comptes : aucune ligne « public ».\n", 0));
	/* Comptes : droits listés ou « * », plafond, suspendu (0) ; comptes illisibles sautés. */
	static const char *const D1[] = {"BASE7", "BASE8"};
	static const char *const D2[] = {"bad name", "BASE7"};
	static const char *const D3[] = {"bad,name"};
	mh_rc_compte v[] = {
	    {.nom = "alice", .empreinte = H_ALICE, .sessions = 1, .droits = D1, .nd = 2},
	    {.nom = "bob", .empreinte = H_ALICE, .sessions = -1, .tous = true},
	    {.nom = "carole", .empreinte = H_ALICE, .sessions = 0, .droits = D2, .nd = 2},
	    {.nom = "dan:x", .empreinte = H_ALICE, .sessions = 1, .tous = true},       /* nom refusé */
	    {.nom = "eve", .empreinte = "mdp-en-clair-jamais", .sessions = 1, .tous = true}, /* clair */
	    {.nom = "fred", .empreinte = H_ALICE, .sessions = 1, .droits = D3, .nd = 1},  /* aucun droit lisible */
	    {.nom = "gus", .empreinte = H_ALICE, .sessions = 1001, .tous = true},        /* plafond hors bornes */
	};
	CHECK(rendu(v, sizeof v / sizeof *v, RES, 1, false,
		    "group:reservees:BASE7\npublic:*,!@reservees\n"
		    "user:alice:" H_ALICE ":1:BASE7,BASE8\n"
		    "user:bob:" H_ALICE ":-1:*\n"
		    "user:carole:" H_ALICE ":0:BASE7\n",
		    4));
	/* Point de montage réservé illisible : sauté (ni groupe vide, ni exception). */
	static const char *const RES2[] = {"a b"};
	CHECK(rendu(nullptr, 0, RES2, 1, false, "public:*\n", 0));

	/* Durée du journal des connexions : 7 jours par défaut, allongée de 8 à 365. */
	CHECK(mh_rc_usage_jours(false, 0) == 0);
	CHECK(mh_rc_usage_jours(false, 400) == 0);
	CHECK(mh_rc_usage_jours(true, 0) == MH_RC_USAGE_DEFAUT);
	CHECK(mh_rc_usage_jours(true, 30) == 30);
	CHECK(mh_rc_usage_jours(true, 730) == 730);
	CHECK(mh_rc_usage_jours(true, 29) == -1);
	CHECK(mh_rc_usage_jours(true, 731) == -1);
	CHECK(mh_rc_usage_jours(true, -5) == -1);
	CHECK(mh_rc_journal_jours(false, 0) == 7);
	CHECK(mh_rc_journal_jours(false, 300) == 7);
	CHECK(mh_rc_journal_jours(true, 8) == 8);
	CHECK(mh_rc_journal_jours(true, 365) == 365);
	CHECK(mh_rc_journal_jours(true, 7) == -1);
	CHECK(mh_rc_journal_jours(true, 366) == -1);
	CHECK(mh_rc_journal_jours(true, -1) == -1);
	CHECK(mh_rc_journal_jours(true, INT64_MAX) == -1);

	/* SHA-512 crypt contre crypt(3) du système (source.auth inchangé, rover.auth conforme). */
	CHECK(contre_crypt3(200) == 0);

	/* La migration suit les bornes du code. */
	if (argc > 1) {
		FILE *f = fopen(argv[1], "rb");
		CHECK(f != nullptr);
		if (f) {
			char m[8192];
			size_t n = fread(m, 1, sizeof m - 1, f);
			m[n] = 0;
			fclose(f);
			CHECK(strstr(m, "'^[A-Za-z0-9._@+-]{1,64}$'") != nullptr);
			CHECK(strstr(m, "max_sessions BETWEEN 1 AND 1000") != nullptr);
			CHECK(strstr(m, "'^[A-Za-z0-9_.-]{1,100}$'") != nullptr);
		}
	}
	printf("rovers_comptes : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
