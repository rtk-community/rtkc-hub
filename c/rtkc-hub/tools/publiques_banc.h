/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture des données d'un jeu de comparaison des pages publiques (tools/pub_banc.c) : le champ
 * « donnees » devient les structures que le hub remplit depuis sa base (publiques.h). Les chaînes
 * sont prêtées par l'objet JSON, qui doit vivre jusqu'à mh_pub_banc_liberer.
 */
#ifndef MH_PUBLIQUES_BANC_H
#define MH_PUBLIQUES_BANC_H

#include <stddef.h>

#include <jansson.h>

#include "publiques.h"

typedef struct {
	mh_pub_requete q;
	mh_pub_reglages r;
	mh_pub_donnees d;
	void *mem[8];
	size_t nmem;
} mh_pub_banc;

/* 0, ou -1 et la raison (jeu mal écrit). */
int mh_pub_banc_lire(json_t *donnees, mh_pub_banc *b, char *raison, size_t n);
void mh_pub_banc_liberer(mh_pub_banc *b);

#endif
