// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'adaptateur du moteur WebAssembly (src/wasm/moteur.c ; modules-externes.md § 4) :
// examen des modules (import, fonction de démarrage, mémoire et table de départ), chargement des
// modules d'essai (tests/wasm/*.c, compilés par le Makefile dans $CASTER_WASM_DOSSIER, défaut
// build/wasm), modules hostiles arrêtés (boucle, piège, mémoire), instance refaite après une
// erreur, sortie relue et revérifiée (longueur, CRC-24Q).

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

#include "harnais.h"
#include "rtcm/decoupe.h"
#include "wasm/moteur.h"

static const struct wasm_bornes BORNES = {.pages_max = 4, .instructions = 1000000};

// Modules écrits à la main (octets du format binaire), fabriqués par un petit script :
//  - REMPLIR_UNE : filtre dont `filtre` fait un memory.fill de 4 pages (262 144 octets), puis rend 0 ;
//  - REMPLIR_BOUCLE : le même memory.fill dans une boucle sans fin ;
//  - COPIER_UNE : un memory.copy de 131 072 octets, puis rend 0 ;
//  - CTORS, POST_INSTANTIATE, INITIALIZE : une fonction () -> () qui boucle sans fin, exportée
//    sous un nom que le moteur appelle de lui-même à l'instance (sans plafond d'instructions) ;
//  - EXPORT_AUTRE : la même, sous un autre nom ; EXPORT_GLOBALE : une globale exportée ;
//  - ELEMENTS : segment d'éléments qui annonce 2^26 indices de fonctions (le lecteur du moteur
//    réservait 1,6 Gio avant de les lire).
// 93 octets
static const uint8_t M_REMPLIR_UNE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x0a, 0x02, 0x60, 0x00, 0x01, 0x7f, 0x60,
	0x01, 0x7f, 0x01, 0x7f, 0x03, 0x03, 0x02, 0x00, 0x01, 0x05, 0x04, 0x01, 0x01, 0x04, 0x04, 0x07,
	0x23, 0x03, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72, 0x79, 0x02, 0x00, 0x0d, 0x66, 0x69, 0x6c, 0x74,
	0x72, 0x65, 0x5f, 0x74, 0x61, 0x6d, 0x70, 0x6f, 0x6e, 0x00, 0x00, 0x06, 0x66, 0x69, 0x6c, 0x74,
	0x72, 0x65, 0x00, 0x01, 0x0a, 0x17, 0x02, 0x04, 0x00, 0x41, 0x00, 0x0b, 0x10, 0x00, 0x41, 0x00,
	0x41, 0xab, 0x01, 0x41, 0x80, 0x80, 0x10, 0xfc, 0x0b, 0x00, 0x41, 0x00, 0x0b
};
// 98 octets
static const uint8_t M_REMPLIR_BOUCLE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x0a, 0x02, 0x60, 0x00, 0x01, 0x7f, 0x60,
	0x01, 0x7f, 0x01, 0x7f, 0x03, 0x03, 0x02, 0x00, 0x01, 0x05, 0x04, 0x01, 0x01, 0x04, 0x04, 0x07,
	0x23, 0x03, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72, 0x79, 0x02, 0x00, 0x0d, 0x66, 0x69, 0x6c, 0x74,
	0x72, 0x65, 0x5f, 0x74, 0x61, 0x6d, 0x70, 0x6f, 0x6e, 0x00, 0x00, 0x06, 0x66, 0x69, 0x6c, 0x74,
	0x72, 0x65, 0x00, 0x01, 0x0a, 0x1c, 0x02, 0x04, 0x00, 0x41, 0x00, 0x0b, 0x15, 0x00, 0x03, 0x40,
	0x41, 0x00, 0x41, 0xab, 0x01, 0x41, 0x80, 0x80, 0x10, 0xfc, 0x0b, 0x00, 0x0c, 0x00, 0x0b, 0x41,
	0x00, 0x0b
};
// 95 octets
static const uint8_t M_COPIER_UNE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x0a, 0x02, 0x60, 0x00, 0x01, 0x7f, 0x60,
	0x01, 0x7f, 0x01, 0x7f, 0x03, 0x03, 0x02, 0x00, 0x01, 0x05, 0x04, 0x01, 0x01, 0x04, 0x04, 0x07,
	0x23, 0x03, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72, 0x79, 0x02, 0x00, 0x0d, 0x66, 0x69, 0x6c, 0x74,
	0x72, 0x65, 0x5f, 0x74, 0x61, 0x6d, 0x70, 0x6f, 0x6e, 0x00, 0x00, 0x06, 0x66, 0x69, 0x6c, 0x74,
	0x72, 0x65, 0x00, 0x01, 0x0a, 0x19, 0x02, 0x04, 0x00, 0x41, 0x00, 0x0b, 0x12, 0x00, 0x41, 0x00,
	0x41, 0x80, 0x80, 0x08, 0x41, 0x80, 0x80, 0x08, 0xfc, 0x0a, 0x00, 0x00, 0x41, 0x00, 0x0b
};
// 66 octets
static const uint8_t M_CTORS[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02,
	0x01, 0x00, 0x05, 0x03, 0x01, 0x00, 0x01, 0x07, 0x1e, 0x02, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72,
	0x79, 0x02, 0x00, 0x11, 0x5f, 0x5f, 0x77, 0x61, 0x73, 0x6d, 0x5f, 0x63, 0x61, 0x6c, 0x6c, 0x5f,
	0x63, 0x74, 0x6f, 0x72, 0x73, 0x00, 0x00, 0x0a, 0x09, 0x01, 0x07, 0x00, 0x03, 0x40, 0x0c, 0x00,
	0x0b, 0x0b
};
// 67 octets
static const uint8_t M_POST_INSTANTIATE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02,
	0x01, 0x00, 0x05, 0x03, 0x01, 0x00, 0x01, 0x07, 0x1f, 0x02, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72,
	0x79, 0x02, 0x00, 0x12, 0x5f, 0x5f, 0x70, 0x6f, 0x73, 0x74, 0x5f, 0x69, 0x6e, 0x73, 0x74, 0x61,
	0x6e, 0x74, 0x69, 0x61, 0x74, 0x65, 0x00, 0x00, 0x0a, 0x09, 0x01, 0x07, 0x00, 0x03, 0x40, 0x0c,
	0x00, 0x0b, 0x0b
};
// 60 octets
static const uint8_t M_INITIALIZE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02,
	0x01, 0x00, 0x05, 0x03, 0x01, 0x00, 0x01, 0x07, 0x18, 0x02, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72,
	0x79, 0x02, 0x00, 0x0b, 0x5f, 0x69, 0x6e, 0x69, 0x74, 0x69, 0x61, 0x6c, 0x69, 0x7a, 0x65, 0x00,
	0x00, 0x0a, 0x09, 0x01, 0x07, 0x00, 0x03, 0x40, 0x0c, 0x00, 0x0b, 0x0b
};
// 54 octets
static const uint8_t M_EXPORT_AUTRE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02,
	0x01, 0x00, 0x05, 0x03, 0x01, 0x00, 0x01, 0x07, 0x12, 0x02, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72,
	0x79, 0x02, 0x00, 0x05, 0x61, 0x75, 0x74, 0x72, 0x65, 0x00, 0x00, 0x0a, 0x09, 0x01, 0x07, 0x00,
	0x03, 0x40, 0x0c, 0x00, 0x0b, 0x0b
};
// 58 octets
static const uint8_t M_EXPORT_GLOBALE[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02,
	0x01, 0x00, 0x05, 0x03, 0x01, 0x00, 0x01, 0x06, 0x06, 0x01, 0x7f, 0x00, 0x41, 0x00, 0x0b, 0x07,
	0x0e, 0x02, 0x06, 0x6d, 0x65, 0x6d, 0x6f, 0x72, 0x79, 0x02, 0x00, 0x01, 0x67, 0x03, 0x00, 0x0a,
	0x09, 0x01, 0x07, 0x00, 0x03, 0x40, 0x0c, 0x00, 0x0b, 0x0b
};
// 42 octets
static const uint8_t M_ELEMENTS[] = {
	0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60, 0x00, 0x00, 0x03, 0x02,
	0x01, 0x00, 0x04, 0x04, 0x01, 0x70, 0x00, 0x00, 0x09, 0x0a, 0x01, 0x00, 0x41, 0x00, 0x0b, 0x80,
	0x80, 0x80, 0x20, 0x00, 0x0a, 0x04, 0x01, 0x02, 0x00, 0x0b
};

[[nodiscard]] static uint8_t *module(const char *nom, size_t *n)
{
	const char *dossier = getenv("CASTER_WASM_DOSSIER");
	char chemin[512];
	(void)snprintf(chemin, sizeof chemin, "%s/%s.wasm", dossier != nullptr ? dossier : "build/wasm", nom);
	return (uint8_t *)harnais_lire_fichier(chemin, n);
}

[[nodiscard]] static struct wasm_module *charger(const char *nom, enum wasm_crochet k, const struct wasm_bornes *b,
						 struct erreur *err)
{
	size_t n = 0;
	uint8_t *o = module(nom, &n);
	if (o == nullptr) {
		return nullptr;
	}
	struct wasm_module *m = wasm_charger(k, o, n, b, err);
	free(o);
	return m;
}

// Trame RTCM 3 juste : type `type`, `charge` octets de message (type compris, 2 au moins).
[[nodiscard]] static size_t trame(unsigned int type, size_t charge, uint8_t t[RTCM_TRAME_MAX])
{
	memset(t, 0, RTCM_TRAME_MAX);
	t[0] = RTCM_PREAMBULE;
	t[1] = (uint8_t)(charge >> 8);
	t[2] = (uint8_t)charge;
	t[3] = (uint8_t)(type >> 4);
	t[4] = (uint8_t)((type & 15) << 4);
	for (size_t k = 5; k < 3 + charge; k++) {
		t[k] = (uint8_t)(k * 7);
	}
	uint32_t crc = rtcm_crc24q(t, 3 + charge);
	t[3 + charge] = (uint8_t)(crc >> 16);
	t[4 + charge] = (uint8_t)(crc >> 8);
	t[5 + charge] = (uint8_t)crc;
	return charge + 6;
}

static void essai_examen(void)
{
	struct erreur err = {};
	static const uint8_t vide[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
	VERIFIE(wasm_examiner(vide, sizeof vide, 4, &err));
	static const uint8_t version2[] = {0, 'a', 's', 'm', 2, 0, 0, 0};
	VERIFIE(!wasm_examiner(version2, sizeof version2, 4, &err));
	VERIFIE(!wasm_examiner(vide, 4, 4, &err));
	// Un import (« env.f », fonction de type 0).
	static const uint8_t import[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 2, 7, 1, 3, 'e', 'n', 'v', 1, 'f', 0, 0};
	VERIFIE(!wasm_examiner(import, sizeof import, 4, &err));
	VERIFIE(strstr(err.texte, "imports") != nullptr);
	// Section des imports vide : admise (aucun import).
	static const uint8_t import0[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 2, 1, 0};
	VERIFIE(wasm_examiner(import0, sizeof import0, 4, &err));
	// Fonction de démarrage.
	static const uint8_t debut[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 8, 1, 0};
	VERIFIE(!wasm_examiner(debut, sizeof debut, 4, &err));
	// Mémoire de départ : 4 pages admises, 5 refusées ; deux mémoires ; mémoire partagée (3).
	static const uint8_t mem4[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 5, 3, 1, 0, 4};
	static const uint8_t mem5[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 5, 3, 1, 0, 5};
	static const uint8_t mem2[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 5, 5, 2, 0, 1, 0, 1};
	static const uint8_t partagee[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 5, 4, 1, 3, 1, 2};
	VERIFIE(wasm_examiner(mem4, sizeof mem4, 4, &err));
	VERIFIE(!wasm_examiner(mem5, sizeof mem5, 4, &err));
	VERIFIE(!wasm_examiner(mem2, sizeof mem2, 4, &err));
	VERIFIE(!wasm_examiner(partagee, sizeof partagee, 4, &err));
	static const uint8_t mem0[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 5, 3, 1, 0, 0};
	VERIFIE(!wasm_examiner(mem0, sizeof mem0, 4, &err));
	// Nombre d'éléments plus grand que la section (données : 2^31 annoncés dans 6 octets).
	static const uint8_t donnees[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 11, 6, 0x80, 0x80, 0x80, 0x80, 0x08, 0};
	VERIFIE(!wasm_examiner(donnees, sizeof donnees, 4, &err));
	static const uint8_t compte12[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 12, 5, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
	VERIFIE(!wasm_examiner(compte12, sizeof compte12, 4, &err));
	// Une fonction de 2^32 - 1 variables locales (un groupe), puis de 10 000 (admise).
	static const uint8_t locales[] = {0,    'a',  's',  'm',  1,    0,    0,    0, 10, 10,
					  1,    8,    1,    0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x7F, 0x0B};
	VERIFIE(!wasm_examiner(locales, sizeof locales, 4, &err));
	VERIFIE(strstr(err.texte, "variables locales") != nullptr);
	static const uint8_t locales_ok[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 10, 7, 1, 5, 1, 0x90, 0x4E, 0x7F, 0x0B};
	VERIFIE(wasm_examiner(locales_ok, sizeof locales_ok, 4, &err));
	// Table de 2 000 éléments au départ (plafond WASM_TABLE_MAX).
	static const uint8_t table[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 4, 5, 1, 0x70, 0, 0xD0, 0x0F};
	VERIFIE(!wasm_examiner(table, sizeof table, 4, &err));
	// Section coupée, LEB128 trop long.
	static const uint8_t coupee[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 1, 9, 0};
	static const uint8_t leb[] = {0, 'a', 's', 'm', 1, 0, 0, 0, 1, 0x80, 0x80, 0x80, 0x80, 0x80, 0};
	VERIFIE(!wasm_examiner(coupee, sizeof coupee, 4, &err));
	VERIFIE(!wasm_examiner(leb, sizeof leb, 4, &err));
	// Le module vide passe l'examen mais pas le chargement (ni mémoire, ni exportations).
	VERIFIE(wasm_charger(WASM_REGLE, vide, sizeof vide, &BORNES, &err) == nullptr);
	VERIFIE(strstr(err.texte, "sans mémoire") != nullptr);
}

static void essai_refus(void)
{
	struct erreur err = {};
	// Module qui demande une fonction de l'hôte : refusé avant d'être lancé.
	VERIFIE(charger("import", WASM_REGLE, &BORNES, &err) == nullptr);
	VERIFIE(strstr(err.texte, "imports") != nullptr);
	// Bon module, mauvais crochet : exportations attendues absentes.
	VERIFIE(charger("regle", WASM_FILTRE, &BORNES, &err) == nullptr);
	VERIFIE(charger("filtre", WASM_REGLE, &BORNES, &err) == nullptr);
	// Octets qui ne sont pas un module.
	static const uint8_t texte[] = "pas un module";
	VERIFIE(wasm_charger(WASM_REGLE, texte, sizeof texte, &BORNES, &err) == nullptr);
	// Module coupé : refusé par le lecteur du moteur.
	size_t n = 0;
	uint8_t *o = module("regle", &n);
	VERIFIE(o != nullptr && n > 40);
	if (o != nullptr) {
		VERIFIE(wasm_charger(WASM_REGLE, o, n - 20, &BORNES, &err) == nullptr);
		free(o);
	}
}

[[nodiscard]] static bool regle(struct wasm_module *m, const char *compte, const char *montage, const char *ip,
				bool *refus, enum wasm_erreur *e)
{
	return wasm_regle_appeler(m, compte, strlen(compte), montage, strlen(montage), ip, strlen(ip), refus, e);
}

static void essai_regle(void)
{
	struct erreur err = {};
	struct wasm_module *m = charger("regle", WASM_REGLE, &BORNES, &err);
	VERIFIE(m != nullptr);
	if (m == nullptr) {
		(void)fprintf(stderr, "regle.wasm : %s\n", err.texte);
		return;
	}
	bool refus = true;
	enum wasm_erreur e = WASM_ERREURS;
	VERIFIE(regle(m, "alice", "BASE1", "127.0.0.1", &refus, &e) && !refus);
	VERIFIE(regle(m, "", "BASE1", "127.0.0.1", &refus, &e) && !refus);
	VERIFIE(regle(m, "alice", "REFUS", "127.0.0.1", &refus, &e) && refus);
	VERIFIE(regle(m, "refuse", "BASE1", "127.0.0.1", &refus, &e) && refus);
	VERIFIE(regle(m, "alice", "BASE1", "192.0.2.1", &refus, &e) && refus);
	// Boucle sans fin : arrêtée au plafond ; l'instance est refaite, l'appel suivant marche.
	VERIFIE(!regle(m, "alice", "BOUCLE", "127.0.0.1", &refus, &e) && e == WASM_ERR_PLAFOND && !refus);
	VERIFIE(regle(m, "alice", "BASE1", "127.0.0.1", &refus, &e) && !refus);
	// Lecture hors de la mémoire du module : piège.
	VERIFIE(!regle(m, "alice", "PIEGE", "127.0.0.1", &refus, &e) && e == WASM_ERR_PIEGE);
	// Mémoire : 1 000 pages demandées, le plafond (4) tient ; l'écriture au-delà est un piège.
	VERIFIE(!regle(m, "alice", "GRANDIR", "127.0.0.1", &refus, &e) && e == WASM_ERR_PIEGE);
	VERIFIE(regle(m, "alice", "BASE1", "127.0.0.1", &refus, &e) && !refus);
	// Valeur rendue hors de { 0, 1 }.
	VERIFIE(!regle(m, "alice", "SORTIE", "127.0.0.1", &refus, &e) && e == WASM_ERR_SORTIE);
	// Entrée plus longue que le tampon d'échange.
	char *long_compte = malloc(WASM_TAMPON);
	VERIFIE(long_compte != nullptr);
	if (long_compte != nullptr) {
		memset(long_compte, 'a', WASM_TAMPON - 1);
		long_compte[WASM_TAMPON - 1] = '\0';
		VERIFIE(!regle(m, long_compte, "BASE1", "127.0.0.1", &refus, &e) && e == WASM_ERR_ENTREE);
		free(long_compte);
	}
	// Mauvais crochet pour cet appel.
	uint8_t sortie[RTCM_TRAME_MAX];
	uint8_t t[RTCM_TRAME_MAX];
	size_t ns;
	size_t n = trame(1005, 19, t);
	VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_ABSENT);
	wasm_liberer(m);
	// Plafond bas : une boucle s'arrête vite, un appel ordinaire passe.
	const struct wasm_bornes peu = {.pages_max = 1, .instructions = 1000};
	m = charger("regle", WASM_REGLE, &peu, &err);
	VERIFIE(m != nullptr);
	if (m != nullptr) {
		VERIFIE(!regle(m, "alice", "BOUCLE", "127.0.0.1", &refus, &e) && e == WASM_ERR_PLAFOND);
		VERIFIE(regle(m, "alice", "BASE1", "127.0.0.1", &refus, &e) && !refus);
		VERIFIE(!regle(m, "alice", "GRANDIR", "127.0.0.1", &refus, &e) && e == WASM_ERR_PIEGE);
		wasm_liberer(m);
	}
}

static void essai_filtre(void)
{
	struct erreur err = {};
	struct wasm_module *m = charger("filtre", WASM_FILTRE, &BORNES, &err);
	VERIFIE(m != nullptr);
	if (m == nullptr) {
		(void)fprintf(stderr, "filtre.wasm : %s\n", err.texte);
		return;
	}
	uint8_t t[RTCM_TRAME_MAX];
	uint8_t sortie[RTCM_TRAME_MAX];
	size_t ns = 99;
	enum wasm_erreur e = WASM_ERREURS;
	// Rendue telle quelle.
	size_t n = trame(1004, 30, t);
	VERIFIE(wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && ns == n && memcmp(sortie, t, n) == 0);
	// Réécrite (numéro de station 4 001), CRC refait par le module, revérifiée par le caster.
	n = trame(1005, 19, t);
	VERIFIE(wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && ns == n);
	VERIFIE(wasm_trame_valide(sortie, ns));
	VERIFIE_ENTIERS(((sortie[4] & 0x0F) << 8) | sortie[5], 4001);
	// Retirée.
	n = trame(1230, 8, t);
	VERIFIE(wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && ns == 0);
	// CRC faux rendu : sortie refusée.
	n = trame(1006, 21, t);
	VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_SORTIE && ns == 0);
	// Boucle : plafond ; piège ; longueur hors bornes.
	n = trame(1007, 10, t);
	VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_PLAFOND);
	n = trame(1008, 10, t);
	VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_PIEGE);
	n = trame(1033, 10, t);
	VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_SORTIE);
	// Plus grande trame possible : passe.
	n = trame(1004, 1023, t);
	VERIFIE(n == RTCM_TRAME_MAX);
	VERIFIE(wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && ns == n);
	// Entrée vide ou trop longue.
	VERIFIE(!wasm_filtre_appeler(m, t, 0, sortie, &ns, &e) && e == WASM_ERR_ENTREE);
	VERIFIE(!wasm_filtre_appeler(m, t, RTCM_TRAME_MAX + 1, sortie, &ns, &e) && e == WASM_ERR_ENTREE);
	// Après toutes ces erreurs, l'instance marche encore.
	n = trame(1004, 30, t);
	VERIFIE(wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && ns == n);
	wasm_liberer(m);
}

[[nodiscard]] static double ms_depuis(const struct timespec *t0)
{
	struct timespec t1;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	return (double)(t1.tv_sec - t0->tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0->tv_nsec) / 1e6;
}

// Exports : liste fermée. Un export que le moteur appelle de lui-même à l'instance
// (__wasm_call_ctors, __post_instantiate, _initialize) tournerait sans plafond : refusé avant
// le moteur, comme tout export hors de la liste.
static void essai_exports(void)
{
	static const struct {
		const uint8_t *o;
		size_t n;
	} REFUSES[] = {
		{M_CTORS, sizeof M_CTORS},
		{M_POST_INSTANTIATE, sizeof M_POST_INSTANTIATE},
		{M_INITIALIZE, sizeof M_INITIALIZE},
		{M_EXPORT_AUTRE, sizeof M_EXPORT_AUTRE},
		{M_EXPORT_GLOBALE, sizeof M_EXPORT_GLOBALE},
	};
	for (size_t k = 0; k < sizeof REFUSES / sizeof REFUSES[0]; k++) {
		struct erreur err = {};
		bool refuse = !wasm_examiner(REFUSES[k].o, REFUSES[k].n, 4, &err);
		VERIFIE(refuse && strstr(err.texte, "export") != nullptr);
		if (refuse) { // sinon le chargement bouclerait sans fin (défaut corrigé)
			VERIFIE(wasm_charger(WASM_REGLE, REFUSES[k].o, REFUSES[k].n, &BORNES, &err) == nullptr);
			VERIFIE(wasm_charger(WASM_FILTRE, REFUSES[k].o, REFUSES[k].n, &BORNES, &err) == nullptr);
		}
	}
}

// Opérations en bloc (memory.fill, memory.copy) : une instruction pour 64 octets, retirée du
// plafond avant l'opération (outils/wamr-compteur.patch).
static void essai_bloc(void)
{
	struct erreur err = {};
	const struct wasm_bornes petit = {.pages_max = 4, .instructions = 1000};
	uint8_t t[RTCM_TRAME_MAX];
	uint8_t sortie[RTCM_TRAME_MAX];
	size_t ns = 0;
	enum wasm_erreur e = WASM_ERREURS;
	size_t n = trame(1004, 30, t);
	// 262 144 octets : 4 096 instructions, plus que le plafond de 1 000.
	struct wasm_module *m = wasm_charger(WASM_FILTRE, M_REMPLIR_UNE, sizeof M_REMPLIR_UNE, &petit, &err);
	VERIFIE(m != nullptr);
	if (m != nullptr) {
		VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_PLAFOND);
		wasm_liberer(m);
	}
	// Le même avec le plafond par défaut : passe (trame retirée).
	m = wasm_charger(WASM_FILTRE, M_REMPLIR_UNE, sizeof M_REMPLIR_UNE, &BORNES, &err);
	VERIFIE(m != nullptr);
	if (m != nullptr) {
		VERIFIE(wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && ns == 0);
		wasm_liberer(m);
	}
	// memory.copy de 131 072 octets : 2 048 instructions.
	m = wasm_charger(WASM_FILTRE, M_COPIER_UNE, sizeof M_COPIER_UNE, &petit, &err);
	VERIFIE(m != nullptr);
	if (m != nullptr) {
		VERIFIE(!wasm_filtre_appeler(m, t, n, sortie, &ns, &e) && e == WASM_ERR_PLAFOND);
		wasm_liberer(m);
	}
	// Boucle de memory.fill sur toute la mémoire (4 pages), plafond par défaut : arrêtée en
	// 244 tours (64 Mio écrits) au lieu de 166 667 (43 Gio, 2 s par trame avant le correctif).
	m = wasm_charger(WASM_FILTRE, M_REMPLIR_BOUCLE, sizeof M_REMPLIR_BOUCLE, &BORNES, &err);
	VERIFIE(m != nullptr);
	if (m != nullptr) {
		struct timespec t0;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		bool ok = wasm_filtre_appeler(m, t, n, sortie, &ns, &e);
		double ms = ms_depuis(&t0);
		VERIFIE(!ok && e == WASM_ERR_PLAFOND);
		printf("boucle de memory.fill sur 4 pages, plafond de %u instructions : arrêtée en %.2f ms\n",
		       (unsigned int)BORNES.instructions, ms);
		// Borne large (valgrind et ASan passent aussi par ici) : la mesure est le chiffre imprimé.
		VERIFIE(ms < 1000.0);
		wasm_liberer(m);
	}
}

// Mémoire du moteur : réservoir borné (WASM_RESERVOIR). Un module de 42 octets dont le segment
// d'éléments annonce 2^26 indices est refusé sans que le processus grossisse.
static void essai_reservoir(void)
{
	struct erreur err = {};
	struct rusage r0;
	struct rusage r1;
	VERIFIE(getrusage(RUSAGE_SELF, &r0) == 0);
	VERIFIE(wasm_charger(WASM_FILTRE, M_ELEMENTS, sizeof M_ELEMENTS, &BORNES, &err) == nullptr);
	VERIFIE(getrusage(RUSAGE_SELF, &r1) == 0);
	long kio = r1.ru_maxrss - r0.ru_maxrss;
	printf("module ELEMENTS (%zu octets) : refusé (%s), pic de mémoire du processus + %ld Kio\n",
	       sizeof M_ELEMENTS, err.texte, kio);
	VERIFIE(kio < (long)(WASM_RESERVOIR / 1024));
	size_t utilise = 0;
	size_t pic = 0;
	wasm_moteur_memoire(&utilise, &pic);
	VERIFIE(pic <= WASM_RESERVOIR);
	// Un module ordinaire se charge encore après ce refus (rien n'est resté compté).
	struct wasm_module *m = charger("filtre", WASM_FILTRE, &BORNES, &err);
	VERIFIE(m != nullptr);
	size_t avec = 0;
	wasm_moteur_memoire(&avec, &pic);
	printf("réservoir : %zu octets pour le filtre d'essai chargé (instance comprise, mémoire linéaire à part)\n",
	       avec - utilise);
	wasm_liberer(m);
	size_t apres = 0;
	wasm_moteur_memoire(&apres, &pic);
	VERIFIE_ENTIERS(apres, utilise);
}

static void essai_trame(void)
{
	uint8_t t[RTCM_TRAME_MAX];
	size_t n = trame(1005, 19, t);
	VERIFIE(wasm_trame_valide(t, n));
	VERIFIE(!wasm_trame_valide(t, n - 1));
	VERIFIE(!wasm_trame_valide(t, 5));
	t[n - 1] ^= 1;
	VERIFIE(!wasm_trame_valide(t, n));
	t[n - 1] ^= 1;
	t[1] |= 0x04; // bit réservé
	VERIFIE(!wasm_trame_valide(t, n));
	t[1] &= 0x03;
	t[0] = 0xD2;
	VERIFIE(!wasm_trame_valide(t, n));
	n = trame(0, 0, t); // trame vide (6 octets) : admise
	VERIFIE(wasm_trame_valide(t, n));
}

static void essai_noms(void)
{
	VERIFIE_CHAINES(wasm_nom_erreur(WASM_ERR_PIEGE), "piege");
	VERIFIE_CHAINES(wasm_nom_erreur(WASM_ERR_PLAFOND), "plafond_instructions");
	VERIFIE_CHAINES(wasm_nom_erreur(WASM_ERR_SORTIE), "sortie_refusee");
	VERIFIE_CHAINES(wasm_nom_erreur(WASM_ERR_ENTREE), "entree_trop_longue");
	VERIFIE_CHAINES(wasm_nom_erreur(WASM_ERR_ABSENT), "module_absent");
	VERIFIE_CHAINES(wasm_nom_erreur(WASM_ERR_MEMOIRE), "memoire");
	VERIFIE_CHAINES(wasm_nom_crochet(WASM_REGLE), "regle_acces");
	VERIFIE_CHAINES(wasm_nom_crochet(WASM_FILTRE), "filtre_rtcm");
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	struct erreur err = {};
	// Moteur non démarré : chargement refusé (sans plantage).
	size_t n = 0;
	uint8_t *o = module("regle", &n);
	VERIFIE(o != nullptr && wasm_charger(WASM_REGLE, o, n, &BORNES, &err) == nullptr);
	free(o);
	VERIFIE(wasm_moteur_demarrer());
	VERIFIE(wasm_moteur_demarrer()); // une seconde fois : sans effet
	ESSAI(essai_examen);
	ESSAI(essai_refus);
	ESSAI(essai_regle);
	ESSAI(essai_filtre);
	ESSAI(essai_exports);
	ESSAI(essai_bloc);
	ESSAI(essai_reservoir);
	ESSAI(essai_trame);
	ESSAI(essai_noms);
	wasm_moteur_arreter();
	return harnais_bilan();
}
