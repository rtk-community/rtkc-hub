// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'API d'administration en Protobuf (src/api/, contrat docs/contrats/admin-protobuf.md) :
// noms admis, listes (rangées, sans doublon, bornées), fichier d'état (texte exact, lecture
// stricte, droits, écriture d'un coup), journal des révisions (borné), lecture d'une requête
// (vecteurs d'octets exacts du contrat § 3.3, encodage canonique exigé, bornes) et écriture
// d'une réponse (relue par protobuf-c).

#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "api/etat.h"
#include "api/pb.h"
#include "caster_admin.pb-c.h"
#include "harnais.h"

static char dossier[64];

// ---------------------------------------------------------------------------------------------
// Noms et listes.

static void essai_noms(void)
{
	VERIFIE(api_nom_valide("BASE1", 5));
	VERIFIE(api_nom_valide("A:B", 3));
	VERIFIE(api_nom_valide("!~", 2));
	VERIFIE(!api_nom_valide("", 0));
	VERIFIE(!api_nom_valide(nullptr, 0));
	VERIFIE(!api_nom_valide("A B", 3));
	VERIFIE(!api_nom_valide("A/B", 3));
	VERIFIE(!api_nom_valide("A?B", 3));
	VERIFIE(!api_nom_valide("A;B", 3));
	VERIFIE(!api_nom_valide("A\nB", 3));
	VERIFIE(!api_nom_valide("A\x7f", 2));
	VERIFIE(!api_nom_valide("\xc3\xa9", 2));
	VERIFIE(!api_nom_valide("A\0B", 3));
	char long_nom[API_MONTAGE_MAX + 2];
	memset(long_nom, 'X', sizeof long_nom);
	VERIFIE(api_nom_valide(long_nom, API_MONTAGE_MAX));
	VERIFIE(!api_nom_valide(long_nom, API_MONTAGE_MAX + 1));
}

static void essai_listes(void)
{
	struct api_etat e = {};
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE2", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE1", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE3", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE1", true), API_DEJA);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "BASE1", false), API_DEJA);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "A B", true), API_NOM);
	VERIFIE_ENTIERS(e.listes[API_QUARANTAINE].nb, 3);
	VERIFIE_CHAINES(e.listes[API_QUARANTAINE].noms[0], "BASE1");
	VERIFIE_CHAINES(e.listes[API_QUARANTAINE].noms[1], "BASE2");
	VERIFIE_CHAINES(e.listes[API_QUARANTAINE].noms[2], "BASE3");
	VERIFIE(api_etat_contient(&e, API_QUARANTAINE, "BASE2"));
	VERIFIE(!api_etat_contient(&e, API_ARRET, "BASE2"));
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE2", false), API_CHANGE);
	VERIFIE(!api_etat_contient(&e, API_QUARANTAINE, "BASE2"));
	VERIFIE_CHAINES(e.listes[API_QUARANTAINE].noms[1], "BASE3");
	struct api_etat copie;
	VERIFIE(api_etat_copier(&e, &copie));
	VERIFIE_ENTIERS(api_etat_changer(&copie, API_QUARANTAINE, "BASE1", false), API_CHANGE);
	VERIFIE(api_etat_contient(&e, API_QUARANTAINE, "BASE1")); // l'original ne bouge pas
	api_etat_liberer(&copie);
	api_etat_liberer(&e);
	// Borne : API_NOMS_MAX noms par liste, pas un de plus ; l'autre liste a la sienne.
	for (int k = 0; k < API_NOMS_MAX; k++) {
		char n[16];
		(void)snprintf(n, sizeof n, "M%04d", k);
		VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, n, true), API_CHANGE);
	}
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "ENCORE", true), API_PLEIN);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "M0000", true), API_DEJA);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "ENCORE", true), API_CHANGE);
	// Le texte d'un état plein tient dans la borne du fichier, et se relit.
	char *t;
	size_t n;
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	VERIFIE(n <= API_FICHIER_MAX);
	struct api_etat relu;
	struct erreur err;
	VERIFIE(api_etat_lire_texte(t, n, &relu, &err));
	VERIFIE_ENTIERS(relu.listes[API_ARRET].nb, API_NOMS_MAX);
	api_etat_liberer(&relu);
	free(t);
	api_etat_liberer(&e);
}

// ---------------------------------------------------------------------------------------------
// Fichier d'état.

static void essai_texte(void)
{
	struct api_etat e = {};
	char *t;
	size_t n;
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	VERIFIE_ENTIERS(n, 18);
	VERIFIE(memcmp(t, "caster-api-etat-1\n", 18) == 0);
	free(t);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "BASE2", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "Z9", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "A:B", true), API_CHANGE);
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	static const char attendu[] = "caster-api-etat-1\nquarantaine A:B\nquarantaine Z9\narret BASE2\n";
	VERIFIE_ENTIERS(n, sizeof attendu - 1);
	VERIFIE(memcmp(t, attendu, n) == 0);
	struct api_etat relu;
	struct erreur err;
	VERIFIE(api_etat_lire_texte(t, n, &relu, &err));
	VERIFIE(api_etat_contient(&relu, API_QUARANTAINE, "A:B") && api_etat_contient(&relu, API_ARRET, "BASE2"));
	api_etat_liberer(&relu);
	free(t);
	api_etat_liberer(&e);
	// Formes refusées : chacune laisse un état vide et une erreur.
	static const char *const refuses[] = {
		"",
		"caster-api-etat-1",                                   // sans fin de ligne
		"caster-api-etat-2\n",                                 // autre version
		"caster-api-etat-1\r\n",                               // CRLF
		"caster-api-etat-1\nquarantaine BASE1\r\n",            // CRLF
		"caster-api-etat-1\nquarantaine BASE1",                // dernière ligne sans fin
		"caster-api-etat-1\n\n",                               // ligne vide
		"caster-api-etat-1\nquarantaine\n",                    // sans nom
		"caster-api-etat-1\nquarantaine \n",                   // nom vide
		"caster-api-etat-1\nquarantaine  BASE1\n",             // deux espaces
		"caster-api-etat-1\nquarantaine BASE1 \n",             // espace final
		"caster-api-etat-1\nQuarantaine BASE1\n",              // casse
		"caster-api-etat-1\nbloque BASE1\n",                   // mot inconnu
		"caster-api-etat-1\narret A/B\n",                      // nom refusé
		"caster-api-etat-1\narret BASE1\narret BASE1\n",       // doublon
		" caster-api-etat-1\n",
	};
	for (size_t k = 0; k < sizeof refuses / sizeof refuses[0]; k++) {
		struct api_etat x;
		VERIFIE(!api_etat_lire_texte(refuses[k], strlen(refuses[k]), &x, &err));
		VERIFIE(erreur_presente(&err));
		VERIFIE(x.listes[0].nb == 0 && x.listes[1].nb == 0 && x.listes[0].noms == nullptr);
	}
	// Octet nul au milieu d'un nom.
	static const char nul[] = "caster-api-etat-1\narret BA\0SE\n";
	struct api_etat x;
	VERIFIE(!api_etat_lire_texte(nul, sizeof nul - 1, &x, &err));
	// Plus de API_NOMS_MAX noms : refusé.
	size_t taille = 32 + (API_NOMS_MAX + 1) * 16;
	char *trop = malloc(taille);
	size_t p = (size_t)snprintf(trop, taille, "caster-api-etat-1\n");
	for (int k = 0; k <= API_NOMS_MAX; k++) {
		p += (size_t)snprintf(trop + p, taille - p, "arret N%d\n", k);
	}
	VERIFIE(!api_etat_lire_texte(trop, p, &x, &err));
	free(trop);
}

[[nodiscard]] static char *chemin(const char *nom)
{
	static char c[256];
	(void)snprintf(c, sizeof c, "%s/%s", dossier, nom);
	return c;
}

// Révision donnée par le hub dans le fichier d'état (contrat § 5.1) : deux lignes facultatives,
// juste après l'en-tête, dans cet ordre.
static void essai_texte_revision(void)
{
	struct api_etat e = {};
	struct erreur err;
	char *t;
	size_t n;
	// Sans révision du hub : le texte d'avant, octet pour octet (drapeau seul : jamais écrit).
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE1", true), API_CHANGE);
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	static const char avant[] = "caster-api-etat-1\nquarantaine BASE1\n";
	VERIFIE(n == sizeof avant - 1 && memcmp(t, avant, n) == 0);
	free(t);
	e.revision_hub = 7;
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	static const char avec[] = "caster-api-etat-1\nrevision_hub 7\nquarantaine BASE1\n";
	VERIFIE(n == sizeof avec - 1 && memcmp(t, avec, n) == 0);
	free(t);
	e.modifie_localement = true;
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "BASE2", true), API_CHANGE);
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	static const char modifie[] =
		"caster-api-etat-1\nrevision_hub 7\nmodifie_localement\nquarantaine BASE1\narret BASE2\n";
	VERIFIE(n == sizeof modifie - 1 && memcmp(t, modifie, n) == 0);
	struct api_etat relu;
	VERIFIE(api_etat_lire_texte(t, n, &relu, &err));
	VERIFIE(relu.revision_hub == 7 && relu.modifie_localement);
	VERIFIE(api_etat_contient(&relu, API_QUARANTAINE, "BASE1") && api_etat_contient(&relu, API_ARRET, "BASE2"));
	// La copie garde la révision et le drapeau.
	struct api_etat copie;
	VERIFIE(api_etat_copier(&relu, &copie));
	VERIFIE(copie.revision_hub == 7 && copie.modifie_localement);
	api_etat_liberer(&copie);
	VERIFIE(copie.revision_hub == 0 && !copie.modifie_localement);
	api_etat_liberer(&relu);
	free(t);
	api_etat_liberer(&e);
	// Bornes du numéro : 1 et 2⁶⁴ − 1 admis, relus et réécrits à l'identique.
	static const char *const admis[] = {
		"caster-api-etat-1\nrevision_hub 1\n",
		"caster-api-etat-1\nrevision_hub 18446744073709551615\n",
		"caster-api-etat-1\nrevision_hub 18446744073709551615\nmodifie_localement\n",
		"caster-api-etat-1\nrevision_hub 10\narret BASE1\n",
	};
	static const uint64_t valeurs[] = {1, UINT64_MAX, UINT64_MAX, 10};
	for (size_t k = 0; k < sizeof admis / sizeof admis[0]; k++) {
		VERIFIE(api_etat_lire_texte(admis[k], strlen(admis[k]), &relu, &err));
		VERIFIE(relu.revision_hub == valeurs[k]);
		VERIFIE(relu.modifie_localement == (k == 2));
		VERIFIE(api_etat_ecrire_texte(&relu, &t, &n));
		VERIFIE(n == strlen(admis[k]) && memcmp(t, admis[k], n) == 0);
		free(t);
		api_etat_liberer(&relu);
	}
	// Un état plein avec la révision la plus longue et le drapeau tient dans la borne du fichier.
	e.revision_hub = UINT64_MAX;
	e.modifie_localement = true;
	for (int k = 0; k < API_NOMS_MAX; k++) {
		char nom[API_MONTAGE_MAX + 1];
		memset(nom, 'N', API_MONTAGE_MAX);
		nom[API_MONTAGE_MAX] = '\0';
		(void)snprintf(nom, 6, "%05d", k);
		nom[5] = 'N';
		VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, nom, true), API_CHANGE);
		VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, nom, true), API_CHANGE);
	}
	VERIFIE(api_etat_ecrire_texte(&e, &t, &n));
	VERIFIE(n <= API_FICHIER_MAX);
	VERIFIE(api_etat_lire_texte(t, n, &relu, &err));
	VERIFIE(relu.revision_hub == UINT64_MAX && relu.modifie_localement);
	VERIFIE_ENTIERS(relu.listes[API_ARRET].nb, API_NOMS_MAX);
	api_etat_liberer(&relu);
	free(t);
	api_etat_liberer(&e);
	// Formes refusées : chacune laisse un état vide (ni révision, ni drapeau) et une erreur.
	static const char *const refuses[] = {
		"caster-api-etat-1\nrevision_hub 0\n",                              // 0 : jamais écrit
		"caster-api-etat-1\nrevision_hub 07\n",                             // zéro de tête
		"caster-api-etat-1\nrevision_hub 18446744073709551616\n",           // 2⁶⁴
		"caster-api-etat-1\nrevision_hub 99999999999999999999\n",           // débordement, 20 chiffres
		"caster-api-etat-1\nrevision_hub 184467440737095516150\n",          // 21 chiffres
		"caster-api-etat-1\nrevision_hub +7\n",                             // signe
		"caster-api-etat-1\nrevision_hub -7\n",
		"caster-api-etat-1\nrevision_hub\n",                                // sans numéro
		"caster-api-etat-1\nrevision_hub \n",
		"caster-api-etat-1\nrevision_hub  7\n",                             // deux espaces
		"caster-api-etat-1\nrevision_hub 7 \n",                             // espace final
		"caster-api-etat-1\nrevision_hub 7a\n",
		"caster-api-etat-1\nrevision_hub 0x7\n",
		"caster-api-etat-1\nRevision_hub 7\n",                              // casse
		"caster-api-etat-1\nmodifie_localement\n",                          // drapeau sans révision
		"caster-api-etat-1\nquarantaine BASE1\nmodifie_localement\n",
		"caster-api-etat-1\nmodifie_localement\nrevision_hub 7\n",          // ordre
		"caster-api-etat-1\nrevision_hub 7\nrevision_hub 7\n",              // doublon
		"caster-api-etat-1\nrevision_hub 7\nrevision_hub 8\n",
		"caster-api-etat-1\nrevision_hub 7\nmodifie_localement\nmodifie_localement\n",
		"caster-api-etat-1\nquarantaine BASE1\nrevision_hub 7\n",           // après une liste
		"caster-api-etat-1\nrevision_hub 7\nquarantaine BASE1\nmodifie_localement\n",
		"caster-api-etat-1\nrevision_hub 7\nmodifie_localement \n",
		"caster-api-etat-1\nrevision_hub 7\nmodifie_localement 1\n",
		"caster-api-etat-1\nrevision_hub 7\r\n",
		"caster-api-etat-1\nrevision_hub 7",                                // sans fin de ligne
	};
	for (size_t k = 0; k < sizeof refuses / sizeof refuses[0]; k++) {
		struct api_etat x;
		VERIFIE(!api_etat_lire_texte(refuses[k], strlen(refuses[k]), &x, &err));
		VERIFIE(erreur_presente(&err));
		VERIFIE(x.revision_hub == 0 && !x.modifie_localement && x.listes[0].nb == 0 && x.listes[1].nb == 0);
	}
	// Fichier : écrit puis relu, révision et drapeau gardés.
	char f[256];
	(void)snprintf(f, sizeof f, "%s", chemin("revision"));
	struct api_etat g = {.revision_hub = 42, .modifie_localement = true};
	bool absent;
	VERIFIE(api_etat_ecrire(f, &g, &err));
	VERIFIE(api_etat_lire(f, &relu, &absent, &err));
	VERIFIE(!absent && relu.revision_hub == 42 && relu.modifie_localement);
	api_etat_liberer(&relu);
}

static void essai_fichier(void)
{
	struct api_etat e;
	struct erreur err;
	bool absent;
	char f[256];
	(void)snprintf(f, sizeof f, "%s", chemin("etat"));
	// Absent : état vide, pas une erreur.
	VERIFIE(api_etat_lire(f, &e, &absent, &err));
	VERIFIE(absent && e.listes[0].nb == 0 && e.listes[1].nb == 0);
	// Absent dans un dossier absent : erreur (chemin faux, disque non monté), pas un état vide.
	VERIFIE(!api_etat_lire("/nonexistent-caster-essai/etat", &e, &absent, &err));
	VERIFIE(!absent && strstr(err.texte, "dossier") != nullptr);
	VERIFIE(api_etat_lire(f, &e, &absent, &err));
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE1", true), API_CHANGE);
	VERIFIE(api_etat_ecrire(f, &e, &err));
	struct stat st;
	VERIFIE(stat(f, &st) == 0 && (st.st_mode & 0777) == 0600);
	char tmp[300];
	(void)snprintf(tmp, sizeof tmp, "%s.tmp", f);
	VERIFIE(access(tmp, F_OK) != 0); // aucun fichier temporaire laissé
	struct api_etat relu;
	VERIFIE(api_etat_lire(f, &relu, &absent, &err));
	VERIFIE(!absent && api_etat_contient(&relu, API_QUARANTAINE, "BASE1"));
	api_etat_liberer(&relu);
	// Un reste d'écriture interrompue (fichier .tmp) ne gêne pas l'écriture suivante.
	int fd = open(tmp, O_WRONLY | O_CREAT, 0600);
	VERIFIE(fd >= 0);
	if (fd >= 0) {
		close(fd);
	}
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "BASE2", true), API_CHANGE);
	VERIFIE(api_etat_ecrire(f, &e, &err));
	VERIFIE(api_etat_lire(f, &relu, &absent, &err));
	VERIFIE(api_etat_contient(&relu, API_ARRET, "BASE2"));
	api_etat_liberer(&relu);
	// Droits trop larges : illisible (jamais servi à moitié).
	VERIFIE(chmod(f, 0640) == 0);
	VERIFIE(!api_etat_lire(f, &relu, &absent, &err));
	VERIFIE(strstr(err.texte, "droits") != nullptr);
	VERIFIE(chmod(f, 0600) == 0);
	// Lien symbolique : refusé (O_NOFOLLOW).
	char lien[256];
	(void)snprintf(lien, sizeof lien, "%s", chemin("lien"));
	VERIFIE(symlink(f, lien) == 0);
	VERIFIE(!api_etat_lire(lien, &relu, &absent, &err));
	// Dossier à la place du fichier : refusé.
	VERIFIE(!api_etat_lire(dossier, &relu, &absent, &err));
	// Contenu illisible : refusé, avec le numéro de ligne.
	fd = open(chemin("abime"), O_WRONLY | O_CREAT | O_EXCL, 0600);
	VERIFIE(fd >= 0);
	if (fd >= 0) {
		VERIFIE(write(fd, "caster-api-etat-1\nquarantaine BASE1\nquarantaine\n", 48) == 48);
		close(fd);
	}
	VERIFIE(!api_etat_lire(chemin("abime"), &relu, &absent, &err));
	VERIFIE_ENTIERS(err.ligne, 3);
	// Trop gros : refusé sans être lu en entier.
	fd = open(chemin("gros"), O_WRONLY | O_CREAT | O_EXCL, 0600);
	VERIFIE(fd >= 0);
	if (fd >= 0) {
		VERIFIE(ftruncate(fd, (off_t)API_FICHIER_MAX + 1) == 0);
		close(fd);
	}
	VERIFIE(!api_etat_lire(chemin("gros"), &relu, &absent, &err));
	VERIFIE(strstr(err.texte, "trop gros") != nullptr);
	// Dossier absent : écriture refusée, rien de changé.
	VERIFIE(!api_etat_ecrire("/nonexistent-caster-essai/etat", &e, &err));
	api_etat_liberer(&e);
}

// ---------------------------------------------------------------------------------------------
// Journal des révisions.

static void essai_journal(void)
{
	struct api_journal j = {};
	VERIFIE(api_journal_entree(&j, 0) == nullptr);
	for (uint64_t k = 1; k <= API_JOURNAL_MAX + 6; k++) {
		struct api_revision r = {.revision = k, .origine = API_ORIGINE_SIGNAL};
		api_journal_noter(&j, &r);
	}
	VERIFIE_ENTIERS(j.nb, API_JOURNAL_MAX);
	VERIFIE_ENTIERS(api_journal_entree(&j, 0)->revision, 7);
	VERIFIE_ENTIERS(api_journal_entree(&j, API_JOURNAL_MAX - 1)->revision, API_JOURNAL_MAX + 6);
	VERIFIE(api_journal_entree(&j, API_JOURNAL_MAX) == nullptr);
}

// ---------------------------------------------------------------------------------------------
// Lecture d'une requête.

[[nodiscard]] static enum api_lecture lire(const void *o, size_t n, struct api_demande *d)
{
	return api_pb_lire(o, n, d);
}

#define LIRE(octets, d) lire((octets), sizeof(octets) - 1, (d))

static void essai_vecteurs(void)
{
	// Vecteurs du contrat (§ 3.3) : octets exacts qu'un client doit envoyer.
	struct api_demande d;
	VERIFIE_ENTIERS(LIRE("\x0a\x00", &d), API_LU);
	VERIFIE_ENTIERS(d.operation, API_OP_LIRE_ETAT);
	VERIFIE_ENTIERS(LIRE("\x12\x09\x0a\x05" "BASE1\x10\x01", &d), API_LU);
	VERIFIE_ENTIERS(d.operation, API_OP_QUARANTAINE);
	VERIFIE_CHAINES(d.montage, "BASE1");
	VERIFIE(d.active);
	VERIFIE_ENTIERS(LIRE("\x12\x07\x0a\x05" "BASE1", &d), API_LU); // active absent : lever
	VERIFIE(!d.active);
	VERIFIE_ENTIERS(LIRE("\x1a\x09\x0a\x05" "BASE2\x10\x01", &d), API_LU);
	VERIFIE_ENTIERS(d.operation, API_OP_ARRET);
	VERIFIE_CHAINES(d.montage, "BASE2");
	VERIFIE(d.active);
	VERIFIE_ENTIERS(LIRE("\x22\x02\x08\x03", &d), API_LU);
	VERIFIE_ENTIERS(d.operation, API_OP_REVISION);
	VERIFIE_ENTIERS(d.revision_attendue, 3);
	VERIFIE_ENTIERS(LIRE("\x22\x00", &d), API_LU); // révision attendue 0 (absente)
	VERIFIE_ENTIERS(d.revision_attendue, 0);
	VERIFIE_ENTIERS(LIRE("\x22\x04\x08\x03\x10\x2a", &d), API_LU); // démarrage attendu 42
	VERIFIE(d.revision_attendue == 3 && d.demarrage_attendu == 42);
	VERIFIE_ENTIERS(d.revision_hub, 0); // sans révision du hub : comme avant
	// Révision du hub (champ 3) : avec les deux contrôles, seule ; 2⁶⁴ − 1, admis jusqu'au
	// 06/12/2026, refusé depuis (décision du propriétaire : au-delà de 2⁵³ − 1, refusé dès l'API).
	VERIFIE_ENTIERS(LIRE("\x22\x06\x08\x03\x10\x2a\x18\x07", &d), API_LU);
	VERIFIE_ENTIERS(d.operation, API_OP_REVISION);
	VERIFIE(d.revision_attendue == 3 && d.demarrage_attendu == 42 && d.revision_hub == 7);
	VERIFIE_ENTIERS(LIRE("\x22\x02\x18\x07", &d), API_LU);
	VERIFIE(d.revision_attendue == 0 && d.demarrage_attendu == 0 && d.revision_hub == 7);
	VERIFIE_ENTIERS(LIRE("\x22\x0b\x18\xff\xff\xff\xff\xff\xff\xff\xff\xff\x01", &d), API_REVISION_HUB_REFUSEE);
	VERIFIE_ENTIERS(d.revision_hub, 0);
	// Les mêmes, écrits par protobuf-c : mêmes octets.
	Caster__Adminpb__V1__Quarantaine q;
	caster__adminpb__v1__quarantaine__init(&q); // la macro *__INIT ôte un const (-Wcast-qual)
	char nom[] = "BASE1";
	q.montage = nom;
	q.active = 1;
	Caster__Adminpb__V1__Requete r = CASTER__ADMINPB__V1__REQUETE__INIT;
	r.operation_case = CASTER__ADMINPB__V1__REQUETE__OPERATION_QUARANTAINE;
	r.quarantaine = &q;
	uint8_t o[64];
	size_t n = caster__adminpb__v1__requete__pack(&r, o);
	VERIFIE_ENTIERS(n, 11);
	VERIFIE(memcmp(o, "\x12\x09\x0a\x05" "BASE1\x10\x01", 11) == 0);
}

static void essai_refus(void)
{
	struct api_demande d;
	// Vide : aucune opération.
	VERIFIE_ENTIERS(lire("", 0, &d), API_SANS_OPERATION);
	// Illisibles : longueur qui dépasse, type de fil faux, octets au hasard, varint sans fin.
	VERIFIE_ENTIERS(LIRE("\x12\x40\x0a", &d), API_ILLISIBLE);
	VERIFIE_ENTIERS(LIRE("\x12\x09\x0a\x05" "BASE", &d), API_ILLISIBLE);
	VERIFIE_ENTIERS(LIRE("\xff\xff\xff\xff", &d), API_ILLISIBLE);
	VERIFIE_ENTIERS(LIRE("\x22\x02\x08\xff", &d), API_ILLISIBLE);
	VERIFIE_ENTIERS(LIRE("\x0d\x00\x00\x00\x00", &d), API_ILLISIBLE); // fixed32 au numéro du message
	// Non canoniques : champ inconnu (au sommet, dans l'opération), valeur par défaut écrite,
	// champ en double, deux opérations, entier sur trop d'octets, octet nul dans le nom.
	VERIFIE_ENTIERS(LIRE("\x0a\x00\x28\x01", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x0a\x02\x08\x01", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x12\x09\x0a\x05" "BASE1\x10\x00", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x02\x08\x00", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x04\x08\x03\x08\x03", &d), API_NON_CANONIQUE);
	// Révision du hub : 0 écrit, en double, avant les autres champs, sur trop d'octets, sur 11 octets.
	VERIFIE_ENTIERS(LIRE("\x22\x02\x18\x00", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(d.revision_hub, 0);
	VERIFIE_ENTIERS(LIRE("\x22\x04\x08\x03\x18\x00", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x04\x18\x07\x18\x07", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x04\x18\x07\x08\x03", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x03\x18\x87\x00", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(d.revision_hub, 0); // rien rendu d'un refus
	VERIFIE(LIRE("\x22\x0c\x18\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\x01", &d) != API_LU);
	// Révision du hub : 2⁵³ − 1 admise ; 2⁵³ et 2⁶⁴ − 1 refusées dès la lecture, rien rendu.
	VERIFIE_ENTIERS(LIRE("\x22\x0d\x08\x03\x10\x2a\x18\xff\xff\xff\xff\xff\xff\xff\x0f", &d), API_LU);
	VERIFIE(d.operation == API_OP_REVISION && d.revision_hub == API_REVISION_HUB_MAX && d.revision_attendue == 3 &&
		d.demarrage_attendu == 42);
	VERIFIE_ENTIERS(API_REVISION_HUB_MAX, UINT64_C(9007199254740991));
	VERIFIE_ENTIERS(LIRE("\x22\x0d\x08\x03\x10\x2a\x18\x80\x80\x80\x80\x80\x80\x80\x10", &d),
			API_REVISION_HUB_REFUSEE);
	VERIFIE(d.revision_hub == 0 && d.revision_attendue == 0);
	VERIFIE_ENTIERS(LIRE("\x22\x0b\x18\xff\xff\xff\xff\xff\xff\xff\xff\xff\x01", &d), API_REVISION_HUB_REFUSEE);
	VERIFIE_ENTIERS(d.revision_hub, 0);
	// Un numéro trop grand mais mal écrit reste « non canonique » (le contrôle de forme passe d'abord).
	VERIFIE_ENTIERS(LIRE("\x22\x0d\x18\x80\x80\x80\x80\x80\x80\x80\x10\x08\x03\x10\x2a", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x02\x20\x07", &d), API_NON_CANONIQUE); // champ 4 : inconnu
	VERIFIE_ENTIERS(LIRE("\x0a\x00\x22\x02\x08\x03", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x22\x03\x08\x83\x00", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x12\x09\x0a\x05" "BA\0E1\x10\x01", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x12\x0b\x0a\x05" "BASE1\x10\x01\x10\x01", &d), API_NON_CANONIQUE);
	VERIFIE_ENTIERS(LIRE("\x12\x09\x10\x01\x0a\x05" "BASE1", &d), API_NON_CANONIQUE); // ordre des numéros
	// Noms refusés : absent, vide, espace, « / », trop long.
	VERIFIE_ENTIERS(LIRE("\x12\x02\x10\x01", &d), API_NOM_REFUSE);
	VERIFIE_ENTIERS(LIRE("\x1a\x07\x0a\x03" "A B\x10\x01", &d), API_NOM_REFUSE);
	VERIFIE_ENTIERS(LIRE("\x1a\x07\x0a\x03" "A/B\x10\x01", &d), API_NOM_REFUSE);
	uint8_t o[256] = {0x12, 0x69, 0x0a, 0x65};
	memset(o + 4, 'X', 101);
	o[105] = 0x10;
	o[106] = 0x01;
	VERIFIE_ENTIERS(lire(o, 107, &d), API_NOM_REFUSE);
	o[1] = 0x68;
	o[3] = 0x64; // 100 octets : admis
	o[104] = 0x10;
	o[105] = 0x01;
	VERIFIE_ENTIERS(lire(o, 106, &d), API_LU);
	VERIFIE_ENTIERS(strlen(d.montage), 100);
	// Corps au-delà de la borne : refusé sans être lu.
	uint8_t *gros = calloc(1, API_REQUETE_MAX + 1);
	VERIFIE_ENTIERS(lire(gros, API_REQUETE_MAX + 1, &d), API_ILLISIBLE);
	free(gros);
}

// Mémoire bornée. (1) Un message admis (canonique, champs connus) dont la lecture dépasse un petit
// budget : refusé pour le budget seul (API_BUDGET), et lu dès que le budget suffit ; le seuil est
// net (en dessous, toujours API_BUDGET, jamais une autre erreur). (2) Un corps de 4 Kio fait de
// champs inconnus, que protobuf-c garde un par un : il dépasse le vrai budget (API_DECODAGE_MAX).
static void essai_budget(void)
{
	uint8_t o[API_REQUETE_MAX] = {0x12, 0x68, 0x0a, 0x64};
	memset(o + 4, 'X', 100);
	o[104] = 0x10;
	o[105] = 0x01;
	struct api_demande d;
	VERIFIE_ENTIERS(lire(o, 106, &d), API_LU);
	size_t seuil = 0;
	int autres = 0;
	for (size_t b = 0; b <= 4096; b++) {
		enum api_lecture l = api_pb_lire_budget(o, 106, b, &d);
		if (l == API_LU && seuil == 0) {
			seuil = b;
		} else if (l != (seuil == 0 ? API_BUDGET : API_LU)) {
			autres++;
		}
	}
	VERIFIE(seuil > 100 && seuil < 4096);
	VERIFIE_ENTIERS(autres, 0);
	VERIFIE_ENTIERS(api_pb_lire_budget(o, 106, seuil - 1, &d), API_BUDGET);
	VERIFIE_ENTIERS(d.operation, API_OP_LIRE_ETAT); // rien rendu d'un refus
	VERIFIE_ENTIERS(d.montage[0], 0);
	size_t n = 0;
	while (n + 2 <= sizeof o) {
		o[n++] = 0x28; // champ 5, varint : inconnu
		o[n++] = 0x01;
	}
	VERIFIE_ENTIERS(lire(o, n, &d), API_BUDGET);
}

// ---------------------------------------------------------------------------------------------
// Écriture d'une réponse.

static void essai_reponse(void)
{
	uint8_t *o;
	size_t n;
	struct api_reponse r = {.statut = API_STATUT_OK, .revision = 4, .rovers_coupes = 2};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	VERIFIE_ENTIERS(n, 6);
	VERIFIE(memcmp(o, "\x08\x01\x10\x04\x20\x02", 6) == 0);
	free(o);
	r = (struct api_reponse){.statut = API_STATUT_MONTAGE_VIRTUEL, .revision = 2, .demarrage = 300};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	VERIFIE(n == 7 && memcmp(o, "\x08\x07\x10\x02\x30\xac\x02", 7) == 0);
	free(o);
	r = (struct api_reponse){.statut = API_STATUT_REVISION_PERIMEE, .revision = 0};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	VERIFIE_ENTIERS(n, 2);
	VERIFIE(memcmp(o, "\x08\x03", 2) == 0);
	free(o);
	r = (struct api_reponse){.statut = API_STATUT_OK, .revision = 1, .avec_resultat = true,
				 .resultat = API_RESULTAT_PARTIEL};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	VERIFIE(n == 6 && memcmp(o, "\x08\x01\x10\x01\x28\x02", 6) == 0);
	free(o);
	// Révision du hub (contrat § 3.3). Adoptée : champ 7. Refusée en bloc : statut 8, résultat
	// REFUSE, révision du hub d'avant, fichiers en défaut (champ 8, un par fichier).
	r = (struct api_reponse){.statut = API_STATUT_OK, .revision = 3, .avec_resultat = true,
				 .resultat = API_RESULTAT_COMPLET, .revision_hub = 7};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	VERIFIE(n == 8 && memcmp(o, "\x08\x01\x10\x03\x28\x01\x38\x07", 8) == 0);
	free(o);
	r = (struct api_reponse){.statut = API_STATUT_REVISION_INCOHERENTE, .revision = 2, .avec_resultat = true,
				 .resultat = API_RESULTAT_REFUSE, .revision_hub = 5,
				 .refus = {.noms = {"host.auth", "blocklist"}, .nb = 2}};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	static const char incoherente[] = "\x08\x08\x10\x02\x28\x03\x38\x05\x42\x09" "host.auth\x42\x09" "blocklist";
	VERIFIE(n == sizeof incoherente - 1 && memcmp(o, incoherente, n) == 0);
	free(o);
	// Tous les noms possibles (API_REFUSES_MAX), relus par protobuf-c ; révision la plus grande.
	r = (struct api_reponse){.statut = API_STATUT_REVISION_INCOHERENTE, .revision_hub = UINT64_MAX,
				 .refus = {.noms = {"caster.yaml", "sourcetable", "source.auth", "host.auth", "blocklist",
						    "rover_auth", "certificat_tls", "wasm_regle", "wasm_filtre"},
					   .nb = API_REFUSES_MAX}};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	Caster__Adminpb__V1__Reponse *mr = caster__adminpb__v1__reponse__unpack(nullptr, n, o);
	VERIFIE(mr != nullptr);
	if (mr != nullptr) {
		VERIFIE_ENTIERS(mr->statut, CASTER__ADMINPB__V1__STATUT__STATUT_REVISION_INCOHERENTE);
		VERIFIE(mr->revision_hub == UINT64_MAX);
		VERIFIE_ENTIERS(mr->n_fichiers_refuses, 9);
		if (mr->n_fichiers_refuses == 9) {
			VERIFIE_CHAINES(mr->fichiers_refuses[0], "caster.yaml");
			VERIFIE_CHAINES(mr->fichiers_refuses[6], "certificat_tls");
			VERIFIE_CHAINES(mr->fichiers_refuses[8], "wasm_filtre");
		}
		caster__adminpb__v1__reponse__free_unpacked(mr, nullptr);
	}
	free(o);
	// État complet, relu par protobuf-c.
	struct api_etat e = {};
	VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, "BASE1", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "BASE2", true), API_CHANGE);
	VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, "BASE0", true), API_CHANGE);
	struct api_journal j = {};
	struct api_revision rv = {.revision = 1, .heure_ms = 1796000000123, .origine = API_ORIGINE_API,
				  .resultat = API_RESULTAT_PARTIEL, .ajoutes = 2, .retires = 1,
				  .gardes = {"source.auth", "blocklist"}, .nb_gardes = 2};
	api_journal_noter(&j, &rv);
	struct api_revision refus = {.revision = 1, .origine = API_ORIGINE_SIGNAL, .resultat = API_RESULTAT_REFUSE};
	api_journal_noter(&j, &refus);
	r = (struct api_reponse){.statut = API_STATUT_OK, .revision = 1, .etat = &e, .journal = &j};
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	// Avec une révision du hub : l'état, la réponse et l'entrée du journal la portent ; sans elle
	// (ci-dessus), pas un octet de plus : la réponse avec révision retrouve celle d'avant une
	// fois ses champs remis à zéro.
	{
		uint8_t *o2;
		size_t n2;
		struct api_etat e2;
		VERIFIE(api_etat_copier(&e, &e2));
		e2.revision_hub = 9;
		e2.modifie_localement = true;
		struct api_journal j2 = j;
		j2.entrees[0].revision_hub = 9;
		struct api_reponse r2 = r;
		r2.etat = &e2;
		r2.journal = &j2;
		r2.revision_hub = 9;
		VERIFIE(api_pb_ecrire(&r2, &o2, &n2));
		// 2 octets (réponse), 2 + 2 (état), 2 (entrée du journal).
		VERIFIE_ENTIERS(n2, n + 8);
		Caster__Adminpb__V1__Reponse *m2 = caster__adminpb__v1__reponse__unpack(nullptr, n2, o2);
		VERIFIE(m2 != nullptr);
		if (m2 != nullptr) {
			VERIFIE_ENTIERS(m2->revision_hub, 9);
			VERIFIE(m2->etat != nullptr && m2->etat->revision_hub == 9 && m2->etat->modifie_localement);
			VERIFIE(m2->etat != nullptr && m2->etat->n_journal == 2 && m2->etat->journal[0]->revision_hub == 9 &&
				m2->etat->journal[1]->revision_hub == 0);
			VERIFIE_ENTIERS(m2->n_fichiers_refuses, 0);
			caster__adminpb__v1__reponse__free_unpacked(m2, nullptr);
		}
		free(o2);
		e2.revision_hub = 0;
		e2.modifie_localement = false;
		j2.entrees[0].revision_hub = 0;
		r2.revision_hub = 0;
		VERIFIE(api_pb_ecrire(&r2, &o2, &n2));
		VERIFIE(n2 == n && memcmp(o, o2, n) == 0);
		free(o2);
		api_etat_liberer(&e2);
	}
	Caster__Adminpb__V1__Reponse *m = caster__adminpb__v1__reponse__unpack(nullptr, n, o);
	VERIFIE(m != nullptr);
	if (m != nullptr) {
		VERIFIE_ENTIERS(m->statut, CASTER__ADMINPB__V1__STATUT__STATUT_OK);
		VERIFIE(m->etat != nullptr);
		if (m->etat != nullptr) {
			const Caster__Adminpb__V1__Etat *x = m->etat;
			VERIFIE_ENTIERS(x->revision, 1);
			VERIFIE(x->n_quarantaines == 1 && strcmp(x->quarantaines[0], "BASE1") == 0);
			VERIFIE(x->n_arrets_urgence == 2 && strcmp(x->arrets_urgence[0], "BASE0") == 0 &&
				strcmp(x->arrets_urgence[1], "BASE2") == 0);
			VERIFIE(x->revision_hub == 0 && !x->modifie_localement && m->revision_hub == 0);
			VERIFIE_ENTIERS(x->n_journal, 2);
			if (x->n_journal == 2) {
				const Caster__Adminpb__V1__EntreeRevision *a = x->journal[0];
				VERIFIE_ENTIERS(a->revision, 1);
				VERIFIE_ENTIERS(a->heure_ms, 1796000000123);
				VERIFIE_ENTIERS(a->origine, CASTER__ADMINPB__V1__ORIGINE__ORIGINE_API);
				VERIFIE_ENTIERS(a->resultat, CASTER__ADMINPB__V1__RESULTAT__RESULTAT_PARTIEL);
				VERIFIE(a->montages_ajoutes == 2 && a->montages_retires == 1);
				VERIFIE(a->n_fichiers_gardes == 2 && strcmp(a->fichiers_gardes[0], "source.auth") == 0 &&
					strcmp(a->fichiers_gardes[1], "blocklist") == 0);
				VERIFIE_ENTIERS(x->journal[1]->resultat, CASTER__ADMINPB__V1__RESULTAT__RESULTAT_REFUSE);
				VERIFIE_ENTIERS(x->journal[1]->origine, CASTER__ADMINPB__V1__ORIGINE__ORIGINE_SIGNAL);
			}
		}
		caster__adminpb__v1__reponse__free_unpacked(m, nullptr);
	}
	free(o);
	// État plein (2 × 1 024 noms de 100 octets, journal plein) : taille bornée.
	api_etat_liberer(&e);
	for (int k = 0; k < API_NOMS_MAX; k++) {
		char nom[API_MONTAGE_MAX + 1];
		memset(nom, 'N', API_MONTAGE_MAX);
		nom[API_MONTAGE_MAX] = '\0';
		(void)snprintf(nom, 6, "%05d", k);
		nom[5] = 'N';
		VERIFIE_ENTIERS(api_etat_changer(&e, API_QUARANTAINE, nom, true), API_CHANGE);
		VERIFIE_ENTIERS(api_etat_changer(&e, API_ARRET, nom, true), API_CHANGE);
	}
	for (int k = 0; k < API_JOURNAL_MAX; k++) {
		api_journal_noter(&j, &rv);
	}
	VERIFIE(api_pb_ecrire(&r, &o, &n));
	VERIFIE(n < (size_t)256 * 1024);
	free(o);
	api_etat_liberer(&e);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	(void)snprintf(dossier, sizeof dossier, "/tmp/caster-essai-api-XXXXXX");
	if (mkdtemp(dossier) == nullptr) {
		perror("mkdtemp");
		return 1;
	}
	ESSAI(essai_noms);
	ESSAI(essai_listes);
	ESSAI(essai_texte);
	ESSAI(essai_texte_revision);
	ESSAI(essai_fichier);
	ESSAI(essai_journal);
	ESSAI(essai_vecteurs);
	ESSAI(essai_refus);
	ESSAI(essai_budget);
	ESSAI(essai_reponse);
	static const char *const fichiers[] = {"etat", "etat.tmp", "lien", "abime", "gros", "revision"};
	for (size_t k = 0; k < sizeof fichiers / sizeof fichiers[0]; k++) {
		(void)unlink(chemin(fichiers[k]));
	}
	(void)rmdir(dossier);
	return harnais_bilan();
}
