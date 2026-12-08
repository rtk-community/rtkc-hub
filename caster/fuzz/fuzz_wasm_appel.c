// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : appel des modules d'essai (tests/wasm/regle.c, filtre.c, compilés par make
// dans $CASTER_WASM_DOSSIER, défaut build/wasm). Premier octet : le crochet. Règle : le reste
// coupé en compte, point de montage et adresse (séparateur 0) ; filtre : le reste devient une
// trame RTCM 3 juste (en-tête et CRC refaits, comme le caster n'en passe pas d'autre). Une trame
// rendue doit être juste, et l'instance doit répondre de nouveau après n'importe quelle erreur.
// Entrée qui commence par « \0asm » : c'est un module quelconque (comme fuzz_wasm_charger), chargé
// pour les deux crochets puis appelé plusieurs fois de suite sur la même instance (erreur, puis
// appel suivant) ; toute trame rendue doit être juste. Les graines $(B)/wasm (modules d'essai)
// tombent dans ce cas. Le fuzz reste borné par sa durée (FUZZ_SECONDS) : rien de plus en CI.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rtcm/decoupe.h"
#include "wasm/moteur.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

[[nodiscard]] static struct wasm_module *charger(const char *nom, enum wasm_crochet k)
{
	const char *dossier = getenv("CASTER_WASM_DOSSIER");
	char chemin[512];
	(void)snprintf(chemin, sizeof chemin, "%s/%s.wasm", dossier != nullptr ? dossier : "build/wasm", nom);
	FILE *f = fopen(chemin, "rb");
	if (f == nullptr) {
		(void)fprintf(stderr, "fuzz_wasm_appel : %s absent (make construit les modules d'essai)\n", chemin);
		abort();
	}
	static uint8_t o[WASM_FICHIER_MAX];
	size_t n = fread(o, 1, sizeof o, f);
	(void)fclose(f);
	const struct wasm_bornes b = {.pages_max = 4, .instructions = 50000};
	struct erreur err;
	struct wasm_module *m = wasm_charger(k, o, n, &b, &err);
	if (m == nullptr) {
		(void)fprintf(stderr, "fuzz_wasm_appel : %s refusé : %s\n", chemin, err.texte);
		abort();
	}
	return m;
}

// Une trame RTCM 3 juste de `charge` octets de message (en-tête et CRC refaits).
[[nodiscard]] static size_t trame_juste(const uint8_t *message, size_t charge, uint8_t trame[RTCM_TRAME_MAX])
{
	charge = charge > 1023 ? 1023 : charge;
	trame[0] = RTCM_PREAMBULE;
	trame[1] = (uint8_t)(charge >> 8);
	trame[2] = (uint8_t)charge;
	memcpy(trame + 3, message, charge);
	uint32_t crc = rtcm_crc24q(trame, 3 + charge);
	trame[3 + charge] = (uint8_t)(crc >> 16);
	trame[4 + charge] = (uint8_t)(crc >> 8);
	trame[5 + charge] = (uint8_t)crc;
	return charge + 6;
}

// Module quelconque : chargé (bornes petites, le fuzz reste rapide), appelé trois fois de suite.
static void module_quelconque(const uint8_t *donnees, size_t taille)
{
	const struct wasm_bornes b = {.pages_max = 2, .instructions = 20000};
	struct erreur err;
	enum wasm_erreur e;
	struct wasm_module *m = wasm_charger(WASM_REGLE, donnees, taille, &b, &err);
	if (m != nullptr) {
		bool refus;
		(void)wasm_regle_appeler(m, "alice", 5, "BASE1", 5, "127.0.0.1", 9, &refus, &e);
		(void)wasm_regle_appeler(m, "", 0, "", 0, "", 0, &refus, &e);
		(void)wasm_regle_appeler(m, (const char *)donnees, taille > 64 ? 64 : taille, "BASE1", 5, "::1", 3,
					 &refus, &e);
		wasm_liberer(m);
	}
	m = wasm_charger(WASM_FILTRE, donnees, taille, &b, &err);
	if (m != nullptr) {
		static const uint8_t MESSAGES[][4] = {{0x3E, 0xD0, 0x00, 0x00}, {0x3E, 0xF0, 0x00, 0x00}, {0x40, 0x70, 0x01, 0x02}};
		for (size_t k = 0; k < sizeof MESSAGES / sizeof MESSAGES[0]; k++) {
			uint8_t trame[RTCM_TRAME_MAX];
			size_t n = trame_juste(MESSAGES[k], sizeof MESSAGES[k], trame);
			uint8_t sortie[RTCM_TRAME_MAX];
			size_t ns;
			if (wasm_filtre_appeler(m, trame, n, sortie, &ns, &e) && ns > 0 && !wasm_trame_valide(sortie, ns)) {
				abort(); // une trame rendue est toujours revérifiée
			}
		}
		wasm_liberer(m);
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	static struct wasm_module *regle;
	static struct wasm_module *filtre;
	if (regle == nullptr) {
		if (!wasm_moteur_demarrer()) {
			abort();
		}
		regle = charger("regle", WASM_REGLE);
		filtre = charger("filtre", WASM_FILTRE);
	}
	if (taille < 1) {
		return 0;
	}
	if (taille >= 4 && memcmp(donnees, "\0asm", 4) == 0) {
		module_quelconque(donnees, taille);
		return 0;
	}
	enum wasm_erreur e;
	if (donnees[0] & 1) {
		const char *t = (const char *)donnees + 1;
		size_t n = taille - 1;
		const char *p1 = memchr(t, 0, n);
		size_t lc = p1 != nullptr ? (size_t)(p1 - t) : n;
		const char *m = p1 != nullptr ? p1 + 1 : t + n;
		size_t reste = (size_t)(t + n - m);
		const char *p2 = memchr(m, 0, reste);
		size_t lm = p2 != nullptr ? (size_t)(p2 - m) : reste;
		const char *ip = p2 != nullptr ? p2 + 1 : m + lm;
		size_t li = (size_t)(t + n - ip);
		bool refus;
		(void)wasm_regle_appeler(regle, t, lc, m, lm, ip, li, &refus, &e);
	} else {
		uint8_t trame[RTCM_TRAME_MAX];
		size_t n = trame_juste(donnees + 1, taille - 1, trame);
		uint8_t sortie[RTCM_TRAME_MAX];
		size_t ns;
		if (wasm_filtre_appeler(filtre, trame, n, sortie, &ns, &e) && ns > 0 &&
		    !wasm_trame_valide(sortie, ns)) {
			abort();
		}
	}
	// Après n'importe quoi, le module répond encore.
	bool refus = true;
	if (!wasm_regle_appeler(regle, "a", 1, "BASE1", 5, "127.0.0.1", 9, &refus, &e) || refus) {
		abort();
	}
	return 0;
}
