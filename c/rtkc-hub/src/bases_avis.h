/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Prévenir le propriétaire » d'une base par courriel, PROPRE AU HUB C (données des maquettes
 * Vigie, chantier 14) : contrôle du message saisi par l'équipe et texte du courriel. Fonctions
 * pures (fuzzées, fuzz/fuzz_bases_avis.c).
 */
#ifndef MH_BASES_AVIS_H
#define MH_BASES_AVIS_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Taille du message (octets UTF-8) ; intervalle entre deux envois à la même base ou au même
 * propriétaire (minutes). */
enum { MH_AVIS_MAX = 2000, MH_AVIS_INTERVALLE_MIN = 60 };

/* Vrai si le message (n octets) est envoyable : UTF-8 valide, 1 à MH_AVIS_MAX octets, au moins un
 * caractère visible, aucun caractère de commande sauf le saut de ligne et la tabulation. */
NODISCARD bool mh_avis_message_ok(const char *s, size_t n);

/* Objet et corps du courriel (terminés par un nul) : base `mp`, compte de l'équipe `auteur`,
 * message `msg` (déjà contrôlé), adresse publique du hub `url` (ou nul). Les sauts de ligne du
 * message sont gardés ; l'objet n'en contient aucun (les caractères de commande de `mp` sont
 * remplacés). 0, ou -1 (mémoire). */
NODISCARD int mh_avis_courriel(const char *mp, size_t mpl, const char *auteur, size_t al, const char *msg,
			       size_t ml, const char *url, mh_buf *objet, mh_buf *corps);

#endif
