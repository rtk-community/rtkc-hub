// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Filtre RTCM d'un point de montage (`rtcm_filter` de caster.yaml ; docs/contrats/rtcm-filtre.md) :
// pour chaque paquet d'une base, ce qu'en reçoit un rover de ce point de montage. Table de 4 096
// actions (une par type) faite une fois à la lecture de la configuration ; la décision ne coûte
// ensuite qu'un accès à cette table. Le filtre est partagé par compte de références : un rover
// garde celui de sa connexion même si un rechargement le change (comme l'actuel).

#ifndef CASTER_RTCM_FILTRE_H
#define CASTER_RTCM_FILTRE_H

#include <stddef.h>
#include <stdint.h>

#include "rtcm/decoupe.h"

enum {
	RTCM_TYPES = 4096, // types sur 12 bits
};

enum rtcm_action : unsigned char {
	RTCM_JETER = 0,   // rien n'est envoyé
	RTCM_PASSER,      // trame envoyée telle quelle (CRC faux compris, comme l'actuel)
	RTCM_EN_MSM4,     // MSM7 converti en MSM4 (`msm7_4`)
	RTCM_EN_MSM3,     // `msm7_3` : chez l'actuel, la même conversion en MSM4 (contrat § 3.4)
};

struct rtcm_filtre {
	size_t refs;
	char *apply;      // point de montage demandé par le rover
	enum rtcm_action action[RTCM_TYPES];
};

// Filtre vide (tout est jeté) pour `apply`, une référence ; nullptr si la mémoire manque.
[[nodiscard]] struct rtcm_filtre *rtcm_filtre_creer(const char *apply);
// Fixe l'action d'un type s'il n'en a pas déjà une (la première règle l'emporte : `pass`, puis
// les `convert` dans l'ordre). Type hors de 1 à 4 095 : ignoré.
void rtcm_filtre_regle(struct rtcm_filtre *f, unsigned int type, enum rtcm_action a);
void rtcm_filtre_prendre(struct rtcm_filtre *f);
// Rend une référence ; libère à la dernière. nullptr admis.
void rtcm_filtre_lacher(struct rtcm_filtre *f);

// Action pour un paquet : octets hors trame jetés ; trame d'un type gardé passée, même au CRC
// faux ; trame à convertir jetée si son CRC est faux (sans journal, comme l'actuel).
[[nodiscard]] enum rtcm_action rtcm_filtre_action(const struct rtcm_filtre *f, const struct rtcm_paquet *p);

#endif
