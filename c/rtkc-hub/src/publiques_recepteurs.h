/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Liste des récepteurs compatibles de la page publique /recepteurs, tenue par l'administrateur
 * (PUT /api/v1/public-pages/receivers, routes_publiques.c). Ce module est pur (jansson seul) : il
 * vérifie la liste envoyée et écrit l'historique de ses changements, daté et sans nom de personne.
 *
 * Forme gardée (clé MH_PUBR_CLE de la table settings) :
 *   {"receivers": [{"brand", "model", "compat": "compatible"|"partial"|"none", "note_fr", "note_en"}],
 *    "history": [{"at": secondes Unix, "text_fr", "text_en"}]}   (plus récent en premier)
 */
#ifndef MH_PUBLIQUES_RECEPTEURS_H
#define MH_PUBLIQUES_RECEPTEURS_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"

#define MH_PUBR_CLE "pages_publiques_recepteurs"
#define MH_PUBR_MAX 2000 /* récepteurs dans la liste */
#define MH_PUBR_HISTO_MAX 500 /* lignes d'historique gardées (les plus anciennes partent) */
#define MH_PUBR_NOM_MAX 80 /* octets d'une marque ou d'un modèle */
#define MH_PUBR_NOTE_MAX 300 /* octets d'une remarque */

typedef struct {
	size_t ajoutes, retires, changes;
} mh_pubr_bilan;

/* Vérifie `demande` ({"receivers": [...]}) et rend dans `*apres` la forme gardée : la liste
 * nettoyée (blancs du début et de la fin retirés, remarques vides omises) et l'historique de
 * `avant` (forme gardée, ou nul) précédé des changements datés `maintenant`. 0, ou -1 et la
 * raison (rien n'est rendu). Refusé : marque ou modèle vide ou trop long, compatibilité inconnue,
 * remarque trop longue, texte qui n'est pas de l'UTF-8 valide ou qui contient un caractère de
 * commande, même récepteur deux fois (marque et modèle, sans tenir compte de la casse), plus de
 * MH_PUBR_MAX lignes, champ inconnu. */
NODISCARD int mh_pubr_appliquer(const json_t *avant, const json_t *demande, int64_t maintenant, json_t **apres,
				mh_pubr_bilan *bilan, char *raison, size_t n);

/* Rang de la compatibilité (« compatible » 0, « partial » 1, « none » 2), -1 si inconnue. */
int mh_pubr_compat(const char *s);

#endif
