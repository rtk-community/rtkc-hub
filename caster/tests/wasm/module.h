/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
/*
 * Modules WebAssembly des essais du caster (tests/test_wasm.c, tests/wasm.py, fuzz/fuzz_wasm_*).
 * Compilés pour wasm32 par le Makefile (WASM_CC : clang-18 -mcpu=mvp, sans libc), jamais en
 * natif. Interface : docs/contrats/caster-yaml.md § Modules WebAssembly (tampon d'échange de
 * 2 048 octets dans la mémoire du module, adresse rendue par `regle_tampon` ou `filtre_tampon`).
 */
#ifndef CASTER_ESSAIS_WASM_MODULE_H
#define CASTER_ESSAIS_WASM_MODULE_H

#define EXPORTE(nom) __attribute__((export_name(nom)))

typedef int int32_t;
typedef unsigned int uint32_t;
typedef unsigned char uint8_t;

enum { TAMPON = 2048 };

/* Mêmes octets ? */
static inline int meme(const uint8_t *a, int n, const char *b)
{
	for (int k = 0; k < n; k++) {
		if (b[k] == '\0' || a[k] != (uint8_t)b[k]) {
			return 0;
		}
	}
	return b[n] == '\0';
}

#endif
