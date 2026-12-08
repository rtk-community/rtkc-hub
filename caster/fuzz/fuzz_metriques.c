// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : page des métriques (src/admin/metriques.c, docs/contrats/metrics.md). Les
// noms de point de montage viennent du réseau (source acceptée par l'entrée « * » de
// source.auth) : ils sont tirés des octets (séparés par 0x00, sans doublon), avec des compteurs
// et des raisons tirés eux aussi. Propriétés : la page est toujours bonne pour le lecteur du
// format (tests/prometheus.h : familles, échappements, ASCII imprimable, aucune série en double,
// donc aucune collision entre deux noms différents) ; chaque nom échappé se relit à l'identique.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../tests/prometheus.h"
#include "admin/metriques.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

enum { NOMS_MAX = 64 };

// Relit une valeur échappée (format puis nom) : vrai si elle redonne `nom`.
[[nodiscard]] static bool relire(const char *e, size_t le, const char *nom)
{
	// 1. Format : « \\ » → « \ », « \" » → « " ».
	char *v = malloc(le + 1);
	char *r = malloc(le + 1);
	if (v == nullptr || r == nullptr) {
		free(v);
		free(r);
		return true; // mémoire : rien à juger
	}
	size_t lv = 0;
	for (size_t k = 0; k < le; k++) {
		if (e[k] == '\\') {
			k++;
			if (k >= le || (e[k] != '\\' && e[k] != '"')) {
				abort();
			}
		}
		v[lv++] = e[k];
	}
	// 2. Nom : « \\ » → « \ », « \xNN » → octet.
	size_t lr = 0;
	for (size_t k = 0; k < lv; k++) {
		if (v[k] != '\\') {
			r[lr++] = v[k];
			continue;
		}
		if (k + 1 < lv && v[k + 1] == '\\') {
			r[lr++] = '\\';
			k++;
		} else if (k + 3 < lv && v[k + 1] == 'x') {
			char h[3] = {v[k + 2], v[k + 3], '\0'};
			char *fin;
			unsigned long o = strtoul(h, &fin, 16);
			if (*fin != '\0' || (o >= 0x20 && o < 0x7F)) {
				abort(); // un octet imprimable n'est jamais écrit « \xNN »
			}
			r[lr++] = (char)o;
			k += 3;
		} else {
			abort();
		}
	}
	bool egal = lr == strlen(nom) && memcmp(r, nom, lr) == 0;
	free(v);
	free(r);
	return egal;
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille < 8) {
		return 0;
	}
	// Compteurs : 8 premiers octets.
	struct metriques_compteurs m = {0};
	uint64_t graine;
	memcpy(&graine, donnees, sizeof graine);
	donnees += 8;
	taille -= 8;
	metriques_fin(&m, (enum metriques_type)(graine % 7), "fin_lue", graine, graine >> 3);
	metriques_erreur_http(&m, (int)(graine % 600));
	metriques_alerte(&m, (unsigned int)(graine % 7), graine);
	m.bans = graine;

	char *copie = malloc(taille + 1);
	if (copie == nullptr) {
		return 0;
	}
	memcpy(copie, donnees, taille);
	copie[taille] = '\0';
	struct metriques_montage montages[NOMS_MAX] = {0};
	size_t nb = 0;
	for (size_t k = 0; k <= taille && nb < NOMS_MAX;) {
		const char *nom = copie + k;
		size_t l = strlen(nom);
		// Raisons tirées du texte (listes fermées : inconnue → « autre »).
		metriques_refus(&m, nom);
		metriques_bascule(&m, nom);
		metriques_fin(&m, MX_CLIENT, nom, 0, l);
		bool doublon = l == 0;
		for (size_t j = 0; j < nb && !doublon; j++) {
			doublon = strcmp(montages[j].nom, nom) == 0;
		}
		if (!doublon) {
			montages[nb] = (struct metriques_montage){
				.nom = nom, .clients = l, .paquets = graine ^ l, .octets = graine + l,
				.age_s = (int64_t)(l % 3) - 1};
			nb++;
			size_t cap = 5 * l + 1;
			char *e = malloc(cap);
			size_t le;
			if (e != nullptr) {
				if (!metriques_echapper(nom, e, cap, &le) || !relire(e, le, nom)) {
					abort();
				}
				if (l > 0 && metriques_echapper(nom, e, le, &le)) {
					abort(); // sortie trop petite d'un octet : refusée
				}
				free(e);
			}
		}
		k += l + 1;
	}
	struct metriques_etat e = {.montages = montages, .nb_montages = nb, .uptime_s = (int64_t)graine};
	char *t;
	size_t n;
	if (metriques_ecrire(&e, &m, &t, &n)) {
		struct prom_lecture l;
		if (!prom_lire(t, n, &l) || l.echantillons < 76) {
			abort();
		}
		free(t);
	}
	free(copie);
	return 0;
}
