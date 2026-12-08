// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : écriture de l'état des points de montage virtuels (src/admin/virtuels.c,
// docs/contrats/admin-api.md § 6.2). Les noms (points de montage, bases, comptes) viennent du
// réseau : ils sont tirés des octets (coupés aux octets nuls), comme les nombres, les genres, les
// distances et les heures. La sortie doit être un JSON lisible par jansson, en ASCII imprimable
// fini par « \n », sous VIRTUELS_CORPS_MAX octets, qui redonne autant d'entrées que d'entrées
// tenues (au plus les bornes). Entiers tirés sous 2^48 : jansson refuse au-delà de 2^63.

#define _POSIX_C_SOURCE 200809L

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "admin/virtuels.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

enum { ENTREES_MAX = 64 };

struct lecteur {
	const uint8_t *p;
	size_t n;
};

[[nodiscard]] static uint64_t nombre(struct lecteur *l, size_t octets)
{
	uint64_t v = 0;
	for (size_t k = 0; k < octets && l->n > 0; k++, l->p++, l->n--) {
		v = (v << 8) | *l->p;
	}
	return v;
}

// Nom : jusqu'au prochain octet nul (exclu), copié dans `tas` (fini par un nul).
[[nodiscard]] static const char *nom(struct lecteur *l, char *tas, size_t *pris, size_t cap)
{
	size_t k = 0;
	while (k < l->n && l->p[k] != 0) {
		k++;
	}
	if (*pris + k + 1 > cap) {
		return "";
	}
	char *d = tas + *pris;
	memcpy(d, l->p, k);
	d[k] = '\0';
	*pris += k + 1;
	size_t avance = k < l->n ? k + 1 : k;
	l->p += avance;
	l->n -= avance;
	return d;
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct lecteur l = {donnees, taille};
	char *tas = malloc(taille + (size_t)3 * ENTREES_MAX + 16);
	if (tas == nullptr) {
		return 0;
	}
	size_t pris = 0;
	size_t cap = taille + (size_t)3 * ENTREES_MAX + 16;
	uint16_t types[] = {1005, 1077};
	struct cfg_convert cv = {.types = {types + 1, 1}, .conversion = CONVERSION_MSM7_3};
	struct cfg_rtcm_filter f = {.pass = {types, 1}, .convert = &cv, .nb_convert = 1};
	struct virtuels_montage m[ENTREES_MAX];
	struct virtuels_rover r[ENTREES_MAX];
	struct virtuels_base b[ENTREES_MAX];
	size_t nm = nombre(&l, 1) % ENTREES_MAX;
	size_t nr = nombre(&l, 1) % ENTREES_MAX;
	size_t nb = nombre(&l, 1) % ENTREES_MAX;
	for (size_t k = 0; k < nm; k++) {
		uint64_t x = nombre(&l, 1);
		m[k] = (struct virtuels_montage){
			.nom = nom(&l, tas, &pris, cap),
			.genre = (x & 1) ? VIRTUELS_VBS : VIRTUELS_NEAR,
			.dans_table = (x & 2) != 0,
			.filtre = (x & 4) ? &f : nullptr,
			.rovers = (size_t)nombre(&l, 2),
		};
	}
	for (size_t k = 0; k < nr; k++) {
		uint64_t x = nombre(&l, 1);
		double d;
		uint64_t bits = nombre(&l, 8);
		memcpy(&d, &bits, sizeof d);
		r[k] = (struct virtuels_rover){
			.id = nombre(&l, 6), // identifiants réels : compteur du service, loin de 2^48
			.montage = nom(&l, tas, &pris, cap),
			.service = (enum virtuels_service)(x % 3),
			.base = (x & 4) ? nom(&l, tas, &pris, cap) : nullptr,
			.distance_m = d,
			.choix_unix_ms = (int64_t)nombre(&l, 8),
			.bascules = nombre(&l, 6),
			.raison = (x & 8) ? "base_plus_proche" : nullptr,
			.compte = (x & 16) ? nom(&l, tas, &pris, cap) : nullptr,
		};
	}
	for (size_t k = 0; k < nb; k++) {
		uint64_t x = nombre(&l, 1);
		b[k] = (struct virtuels_base){
			.nom = nom(&l, tas, &pris, cap),
			.exclusion = (enum virtuels_exclusion)(x % 6),
			.rovers = (size_t)nombre(&l, 2),
			.rovers_virtuels = (size_t)nombre(&l, 2),
		};
	}
	struct virtuels_etat e = {m, nm, nm + (nombre(&l, 1) & 1), r, nr, nr, b, nb, nb};
	char *c;
	size_t n;
	if (!virtuels_ecrire(&e, &c, &n)) {
		free(tas);
		return 0;
	}
	if (n == 0 || n > VIRTUELS_CORPS_MAX || c[n - 1] != '\n' || strlen(c) != n) {
		abort();
	}
	for (size_t k = 0; k + 1 < n; k++) {
		if ((unsigned char)c[k] < 0x20 || (unsigned char)c[k] > 0x7e) {
			abort();
		}
	}
	json_t *j = json_loadb(c, n, 0, nullptr);
	if (j == nullptr || json_array_size(json_object_get(j, "mountpoints")) != nm ||
	    json_array_size(json_object_get(j, "rovers")) != nr || json_array_size(json_object_get(j, "bases")) != nb) {
		abort();
	}
	json_decref(j);
	free(c);
	free(tas);
	return 0;
}
