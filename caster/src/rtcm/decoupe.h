// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Découpage en paquets du flux d'une source (docs/contrats/ntrip.md § 2.2), comme l'actuel le
// fait (banc 08, sonde p20). Les octets sont relayés tels quels ; seul leur regroupement change :
// - un paquet commence par 0xD3 : trame RTCM 3, longueur = 10 bits de poids faible des octets 2
//   et 3 (les 6 bits réservés ne sont pas vérifiés), trame entière = longueur + 6 octets ; elle
//   est rendue complète (une trame coupée attend la suite), CRC-24Q faux compris (signalé) ;
// - sinon, tout ce qui précède le prochain 0xD3 reçu (ou toute l'entrée) est rendu tout de suite
//   comme paquet « hors trame » (journal de l'actuel : « resending N bytes »).
// Mémoire bornée : au plus une trame (1 029 octets) en attente. Fonctions pures.

#ifndef CASTER_RTCM_DECOUPE_H
#define CASTER_RTCM_DECOUPE_H

#include <stddef.h>
#include <stdint.h>

enum {
	RTCM_PREAMBULE = 0xD3,
	RTCM_TRAME_MAX = 1023 + 6,
};

enum rtcm_genre {
	RTCM_TRAME,          // trame au CRC juste
	RTCM_TRAME_CRC_FAUX, // trame au CRC faux, relayée quand même
	RTCM_HORS_TRAME,     // octets hors trame
	RTCM_BRUT,           // octets d'un flux brut (raw_mountpoints) : jamais rendu par le découpeur
};

struct rtcm_decoupe {
	unsigned char tampon[RTCM_TRAME_MAX];
	size_t nb;
};

struct rtcm_paquet {
	const unsigned char *octets;
	size_t longueur;
	enum rtcm_genre genre;
	unsigned int type; // type du message (12 premiers bits) pour une trame d'au moins 2 octets, sinon 0
};

void rtcm_decoupe_init(struct rtcm_decoupe *d);

// Avance sur `entree` ; rend vrai avec un paquet dans `*p` (valable jusqu'à l'appel suivant), et
// `*consomme` octets lus ; faux quand toute l'entrée est consommée sans paquet complet.
[[nodiscard]] bool rtcm_decoupe_avancer(struct rtcm_decoupe *d, const unsigned char *entree, size_t n,
					size_t *consomme, struct rtcm_paquet *p);

// CRC-24Q (RTCM 10403, polynôme 0x1864CFB) de `n` octets.
[[nodiscard]] uint32_t rtcm_crc24q(const unsigned char *octets, size_t n);

#endif
