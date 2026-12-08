// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : partie sans réseau de l'écriture ClickHouse (src/stats/lot.c,
// docs/extensions/clickhouse.md). Premier octet : choix.
//   0. réponse du serveur : extrait pour le journal borné, sans octet hors 0x20-0x7E ;
//   1. adresse (clickhouse_url) : une adresse admise a un hôte, un port et un chemin sûrs ;
//   2. fichier du mot de passe : un mot de passe admis est fait d'octets 0x21-0x7E, borné ;
//   3. événement : une ligne JSONEachRow admise est une seule ligne, et sa colonne `brut`,
//      relue, rend l'événement octet pour octet ;
//   4. file et lots : suite d'ajouts et de lots tirée des octets ; file bornée, ordre gardé,
//      chaque événement compté une fois (parti ou jeté) ;
//   5. réponse de system.parts : les partitions choisies sont des jours antérieurs à aujourd'hui,
//      en ordre croissant, jamais plus que demandé, et leur texte DROP PARTITION est sûr ;
//   6. jeton de déduplication d'un lot : fait de chiffres hexadécimaux, de chiffres et de « - » ;
//   7. réponse de system.tables (durée de vie) : une durée voulue n'est jamais retirée, aucune
//      durée voulue n'est jamais posée, une réponse refusée ne décide rien.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stats/lot.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

enum { MAX = 4096 };

// Relit une chaîne JSON écrite par ch_json_chaine (sous-ensemble : \" \\ \u00XX) ; rend sa longueur
// lue dans `t` (guillemets compris) ou 0.
[[nodiscard]] static size_t relire(const char *t, size_t n, char *sortie, size_t *m)
{
	*m = 0;
	if (n < 2 || t[0] != '"') {
		return 0;
	}
	size_t k = 1;
	while (k < n && t[k] != '"') {
		if (t[k] == '\\') {
			if (k + 1 < n && (t[k + 1] == '"' || t[k + 1] == '\\')) {
				sortie[(*m)++] = t[k + 1];
				k += 2;
			} else if (k + 5 < n && t[k + 1] == 'u' && t[k + 2] == '0' && t[k + 3] == '0') {
				char h[3] = {t[k + 4], t[k + 5], '\0'};
				sortie[(*m)++] = (char)strtoul(h, nullptr, 16);
				k += 6;
			} else {
				return 0;
			}
		} else {
			sortie[(*m)++] = t[k++];
		}
	}
	return k < n ? k + 1 : 0;
}

static void essai_ligne(const char *t, size_t n)
{
	static char sortie[7 * MAX + 16];
	static char relu[MAX];
	size_t m;
	if (!ch_ligne(t, n, sortie, sizeof sortie, &m)) {
		return;
	}
	if (m < 10 || memcmp(sortie, "{\"brut\":", 8) != 0 || sortie[m - 1] != '\n' ||
	    memchr(sortie, '\n', m - 1) != nullptr) {
		abort();
	}
	size_t lr;
	size_t l = relire(sortie + 8, m - 8, relu, &lr);
	if (l == 0 || lr != n || memcmp(relu, t, n) != 0) {
		abort();
	}
}

static void essai_file(const uint8_t *d, size_t n)
{
	struct ch_file f;
	size_t max = 1 + (n > 0 ? d[0] % 16 : 0);
	if (!ch_file_init(&f, max)) {
		return;
	}
	uint64_t ajoutes = 0;
	uint64_t partis = 0;
	int attendu = 1; // plus petit numéro qui peut encore sortir
	int suivant = 1;
	for (size_t k = 1; k < n; k++) {
		if (d[k] & 0x80) {
			char *corps;
			size_t lg;
			size_t nb;
			if (!ch_lot_former(&f, 1 + (d[k] & 7), CH_LOT_OCTETS_MAX, &corps, &lg, &nb)) {
				break;
			}
			// Numéros croissants, jamais deux fois (corps recopié avec un octet nul final).
			char *z = malloc(lg + 1);
			if (z == nullptr) {
				free(corps);
				break;
			}
			if (lg > 0) {
				memcpy(z, corps, lg);
			}
			z[lg] = '\0';
			const char *p = z;
			for (size_t i = 0; i < nb; i++) {
				const char *q = strstr(p, ",\"s\":");
				if (q == nullptr) {
					abort();
				}
				int s = (int)strtol(q + 5, nullptr, 10);
				if (s < attendu) {
					abort();
				}
				attendu = s + 1;
				p = strchr(q, '\n');
				if (p == nullptr) {
					abort();
				}
			}
			partis += nb;
			free(z);
			free(corps);
		} else {
			char e[32];
			int l = snprintf(e, sizeof e, "{\"s\":%d}", suivant++);
			(void)ch_file_ajouter(&f, e, (size_t)l);
			ajoutes++;
		}
		if (f.nb > f.max) {
			abort();
		}
	}
	if (ajoutes != partis + f.jetes + f.nb) {
		abort();
	}
	ch_file_liberer(&f);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0 || taille > MAX) {
		return 0;
	}
	const char *t = (const char *)donnees + 1;
	size_t n = taille - 1;
	char texte[MAX + 1];
	memcpy(texte, t, n);
	texte[n] = '\0';
	switch (donnees[0] % 8) {
	case 0: {
		char e[64];
		ch_extrait(t, n, e, sizeof e);
		size_t l = strlen(e);
		if (l > 63 || l > n) {
			abort();
		}
		for (size_t k = 0; k < l; k++) {
			if ((unsigned char)e[k] < 0x20 || (unsigned char)e[k] > 0x7e) {
				abort();
			}
		}
		break;
	}
	case 1: {
		struct ch_url u;
		struct erreur err;
		if (ch_url_lire(texte, &u, &err)) {
			if (u.port == 0 || u.chemin[0] != '/' || u.hote[0] == '\0' ||
			    strpbrk(u.hote, "/@?#\r\n ") != nullptr || strpbrk(u.chemin, "@?#%\r\n \"") != nullptr) {
				abort();
			}
		}
		break;
	}
	case 2: {
		char m[CH_MOT_DE_PASSE_MAX + 1];
		struct erreur err;
		if (ch_mot_de_passe_lire(t, n, m, &err)) {
			size_t l = strlen(m);
			if (l == 0 || l > CH_MOT_DE_PASSE_MAX) {
				abort();
			}
			for (size_t k = 0; k < l; k++) {
				if ((unsigned char)m[k] < 0x21 || (unsigned char)m[k] > 0x7e) {
					abort();
				}
			}
		}
		break;
	}
	case 3:
		essai_ligne(t, n);
		break;
	case 4:
		essai_file(donnees + 1, n);
		break;
	case 5: {
		struct ch_partition p[8];
		size_t nb;
		uint64_t total;
		uint64_t apres;
		if (ch_menage_choisir(t, n, n > 0 ? (uint64_t)(unsigned char)t[0] : 0, 20261204, p, 8, &nb, &total,
				      &apres)) {
			if (nb > 8 || apres > total) {
				abort();
			}
			for (size_t k = 0; k < nb; k++) {
				char d[512];
				if (strlen(p[k].id) != 8 || strcmp(p[k].id, "20261204") >= 0 ||
				    (k > 0 && strcmp(p[k - 1].id, p[k].id) >= 0) ||
				    !ch_sql_jeter("b", "t", p[k].id, d, sizeof d) || strchr(p[k].id, '\'') != nullptr) {
					abort();
				}
			}
		} else if (nb != 0) {
			abort();
		}
		break;
	}
	case 7: {
		int64_t ttl = n > 0 ? (int64_t)(unsigned char)t[0] % 3 * 91 : 0; // 0, 91 ou 182
		enum ch_ttl_action a = CH_TTL_MODIFIER;
		if (ch_ttl_comparer(t, n, ttl, &a)) {
			if ((ttl > 0 && a == CH_TTL_RETIRER) || (ttl == 0 && a == CH_TTL_MODIFIER)) {
				abort();
			}
		} else if (a != CH_TTL_GARDER) {
			abort();
		}
		break;
	}
	default: {
		char j[CH_JETON_MAX + 1];
		if (ch_lot_jeton(t, n, j, sizeof j)) {
			if (strspn(j, "0123456789abcdef-") != strlen(j) || strlen(j) < 20) {
				abort();
			}
		}
		break;
	}
	}
	return 0;
}
