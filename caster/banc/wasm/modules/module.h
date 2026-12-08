/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
/*
 * Modules d'essai du banc de choix du moteur WebAssembly (docs/extensions/wasm-moteur.md).
 * Compilés pour wasm32 par clang-18 (sans libc), et en natif pour la mesure de référence.
 * Interface : le module donne l'adresse et la taille d'un tampon dans sa mémoire ; l'hôte y
 * écrit l'entrée, appelle la fonction, puis relit le tampon.
 */
#ifndef BANC_WASM_MODULE_H
#define BANC_WASM_MODULE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __wasm__
#define EXPORTE(nom) __attribute__((export_name(nom)))
#else
#define EXPORTE(nom)
#endif

/* Taille du tampon d'échange : une trame RTCM 3 fait au plus 3 + 1023 + 3 = 1029 octets. */
enum { TAMPON_MODULE = 2048 };

#endif
