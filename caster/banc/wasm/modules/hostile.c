/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Module hostile du banc : chaque fonction essaie de sortir des bornes du bac à sable. Le
 * moteur doit l'arrêter (piège) ou la borner, sans jamais arrêter ni corrompre l'hôte.
 */
#include "module.h"

[[nodiscard]] EXPORTE("boucle") int32_t boucle(int32_t x);
[[nodiscard]] EXPORTE("boucle_appels") int32_t boucle_appels(int32_t x);
[[nodiscard]] EXPORTE("grandir") int32_t grandir(int32_t pages);
[[nodiscard]] EXPORTE("lire") int32_t lire(int32_t adresse);
[[nodiscard]] EXPORTE("profond") int32_t profond(int32_t n);

static volatile int32_t compteur;

/* Boucle sans fin, sans aucun appel de fonction à l'intérieur. */
[[nodiscard]] int32_t boucle(int32_t x)
{
	for (;;)
		compteur = compteur + x;
}

[[nodiscard]] __attribute__((noinline)) static int32_t pas(int32_t x)
{
	compteur = compteur + x;
	return compteur;
}

/* Boucle sans fin qui appelle une fonction à chaque tour. */
[[nodiscard]] int32_t boucle_appels(int32_t x)
{
	for (;;)
		x = pas(x) & 7;
}

/* Demande « pages » pages de 64 Kio de plus, une à une, puis écrit le dernier octet de la
 * mémoire annoncée ; rend le nombre de pages obtenues. */
[[nodiscard]] int32_t grandir(int32_t pages)
{
	int32_t obtenu = 0;
#ifdef __wasm__
	for (int32_t i = 0; i < pages; i++) {
		if (__builtin_wasm_memory_grow(0, 1) == (size_t)-1)
			break;
		obtenu++;
	}
	*(volatile uint8_t *)(__builtin_wasm_memory_size(0) * 65536u - 1u) = 1;
#else
	(void)pages;
#endif
	return obtenu;
}

/* Lecture à une adresse choisie par l'appelant (hors de la mémoire du module). */
[[nodiscard]] int32_t lire(int32_t adresse)
{
	return *(volatile int32_t *)(uintptr_t)(uint32_t)adresse;
}

/* Récursion sans fin en pratique (2^31 niveaux ; pas un appel terminal : le résultat passe par
 * une variable volatile après l'appel). */
[[nodiscard]] int32_t profond(int32_t n)
{
	if (n == INT32_MIN)
		return 0;
	compteur = profond(n + 1);
	return compteur;
}
