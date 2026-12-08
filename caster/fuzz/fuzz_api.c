// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecture de l'adresse et du corps de l'API d'administration JSON
// (src/admin/api.c, docs/contrats/admin-api.md § 1) et écriture du JSON à partir de textes venus
// du réseau. Les octets sont pris comme une adresse ou un corps « a=1&b=2 » : chaque paramètre
// trouvé doit pointer dans l'entrée, suivre « nom= », ne pas contenir « & » ; un identifiant
// accepté doit se réécrire à l'identique (zéros de tête mis à part). Puis comme une GGA (heure
// bornée), une trame 1005/1006 (position finie), un point de montage, un User-Agent, une GGA et
// une ligne STR écrits dans `/net` et `/sourcetables` : le JSON doit être relu par jansson.

#define _POSIX_C_SOURCE 200809L

#include <jansson.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "admin/api.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

static void verifier_json(bool ok, char *corps, size_t n)
{
	if (!ok) {
		return; // mémoire : rien à libérer
	}
	if (strlen(corps) != n) {
		abort();
	}
	json_error_t e;
	json_t *j = json_loadb(corps, n, 0, &e);
	if (j == nullptr) {
		abort();
	}
	json_decref(j);
	free(corps);
}

static void parametres(const char *t, size_t n)
{
	static const char *const noms[] = {"user", "password", "id", "mountpoint"};
	for (size_t k = 0; k < sizeof noms / sizeof noms[0]; k++) {
		const char *v = nullptr;
		size_t lv = 0;
		if (!api_parametre(t, n, noms[k], &v, &lv)) {
			continue;
		}
		size_t ln = strlen(noms[k]);
		if (v < t + ln + 1 || v + lv > t + n || memchr(v, '&', lv) != nullptr || v[-1] != '=' ||
		    memcmp(v - 1 - ln, noms[k], ln) != 0 || (v - 1 - ln != t && v[-2 - (ptrdiff_t)ln] != '&')) {
			abort();
		}
		uint64_t id;
		if (api_identifiant(v, lv, &id)) {
			size_t z = 0;
			while (z + 1 < lv && v[z] == '0') {
				z++;
			}
			char b[24];
			int r = snprintf(b, sizeof b, "%llu", (unsigned long long)id);
			if (r <= 0 || (size_t)r != lv - z || memcmp(b, v + z, lv - z) != 0) {
				abort();
			}
		}
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	const char *t = (const char *)donnees;
	parametres(t, taille);

	struct api_gga g;
	api_gga_champs(t, taille, &g);
	if (strlen(g.utc) >= API_UTC_MAX || !isfinite(g.hdop) || !isfinite(g.altitude)) {
		abort();
	}
	struct api_position p = {0};
	if (api_position_trame(donnees, taille, &p) && (!isfinite(p.lat) || !isfinite(p.lon))) {
		abort();
	}

	// Textes : l'entrée coupée en quatre aux octets nuls (texte C).
	char *copie = malloc(taille + 1);
	if (copie == nullptr) {
		return 0;
	}
	memcpy(copie, donnees, taille);
	copie[taille] = '\0';
	const char *morceaux[4] = {"", "", "", ""};
	size_t k = 0;
	for (size_t i = 0; i < 4 && k <= taille; i++) {
		morceaux[i] = copie + k;
		k += strlen(copie + k) + 1;
	}
	struct api_connexion c = {
		.id = taille,
		.type = "client",
		.montage = morceaux[0],
		.user_agent = morceaux[1],
		.compte = morceaux[3],
		.client = true,
		.montage_servi = morceaux[0],
		.distance_lue = true,
		.distance_km = g.hdop,
		.position = true,
		.lat = g.altitude,
		.gga = morceaux[2],
		.debut_ms = (int64_t)taille * 1000003,
	};
	char *corps;
	size_t n;
	bool ok = api_ecrire_net(&c, 1, &corps, &n);
	verifier_json(ok, corps, n);
	struct api_str s = {.nom = morceaux[0], .ligne = morceaux[1], .lat = p.lat, .lon = p.lon};
	ok = api_ecrire_tables(&s, 1, &corps, &n);
	verifier_json(ok, corps, n);
	struct api_base b = {.nom = morceaux[0], .dernier_paquet_s = -1};
	ok = api_ecrire_sources(morceaux[1], 1, (int64_t)taille, &b, 1, &corps, &n);
	verifier_json(ok, corps, n);
	free(copie);
	return 0;
}
