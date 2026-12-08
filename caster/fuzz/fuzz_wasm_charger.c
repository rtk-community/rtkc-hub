// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : chargement d'un module WebAssembly (src/wasm/moteur.c). Les octets sont un
// module : examen, lecteur complet du moteur, contrôles, instance bornée, pour les deux crochets ;
// un module chargé est appelé une fois (règle et filtre), et une trame rendue doit être juste.
// Graines : les modules d'essai ($(B)/wasm, passés par make fuzz) et fuzz/wasm_charger.dict.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rtcm/decoupe.h"
#include "wasm/moteur.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	static bool pret;
	if (!pret) {
		if (!wasm_moteur_demarrer()) {
			abort();
		}
		pret = true;
	}
	// Bornes petites : le fuzz reste rapide, et un plafond atteint est un cas comme un autre.
	const struct wasm_bornes b = {.pages_max = 2, .instructions = 20000};
	struct erreur err;
	struct wasm_module *m = wasm_charger(WASM_REGLE, donnees, taille, &b, &err);
	if (m != nullptr) {
		bool refus;
		enum wasm_erreur e;
		(void)wasm_regle_appeler(m, "alice", 5, "BASE1", 5, "127.0.0.1", 9, &refus, &e);
		wasm_liberer(m);
	}
	m = wasm_charger(WASM_FILTRE, donnees, taille, &b, &err);
	if (m != nullptr) {
		static const uint8_t trame[] = {0xD3, 0x00, 0x02, 0x3E, 0xD0, 0x00, 0x00, 0x00};
		uint8_t t[sizeof trame];
		memcpy(t, trame, sizeof t);
		uint32_t crc = rtcm_crc24q(t, 5);
		t[5] = (uint8_t)(crc >> 16);
		t[6] = (uint8_t)(crc >> 8);
		t[7] = (uint8_t)crc;
		uint8_t sortie[RTCM_TRAME_MAX];
		size_t ns;
		enum wasm_erreur e;
		if (wasm_filtre_appeler(m, t, sizeof t, sortie, &ns, &e) && ns > 0 && !wasm_trame_valide(sortie, ns)) {
			abort(); // une trame rendue est toujours revérifiée
		}
		wasm_liberer(m);
	}
	return 0;
}
