/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu d'une base, parties propres au hub (port de crates/hub/src/survey.rs) : produits IGS/CODE
 * (dépôt manuel, puis téléchargement des finaux avant les rapides) et lancement de `post` dans un programme à
 * part. Le calcul est dans leve_calcul.h, commun au hub et à la Station. La boucle du service (enregistrement
 * du flux, calcul d'un levé en base) est dans ppp_live.c.
 */
#ifndef MH_SURVEY_H
#define MH_SURVEY_H

#include <stddef.h>

#include "compat.h"
#include "leve_calcul.h"

/* fetch(url, dest) : 1 si obtenu (ou déjà là), 0 sinon, -1 et le message (erreur qui arrête la
 * recherche : décompression impossible, écriture). */
NODISCARD int mh_survey_fetch(const char *url, const char *dest, char *err, size_t el);
/* manual_products(dossier, jours) : 1 et *out si complet, 0 sinon. */
NODISCARD int mh_survey_manual_products(const char *dir, const mh_survey_day *days, size_t nd,
					mh_survey_products *out);
/* find_products avec les familles données (essais : modèles réécrits vers 127.0.0.1) :
 * 1 et *out, 0 (aucun jeu), -1 et le message. */
NODISCARD int mh_survey_find_products_in(const mh_survey_family *fams, size_t nf, const mh_survey_day *days,
					 size_t nd, bool want_final_only, mh_survey_products *out, char *err,
					 size_t el);
/* find_products (familles du Rust). */
NODISCARD int mh_survey_find_products(const mh_survey_day *days, size_t nd, bool want_final_only,
				      mh_survey_products *out, char *err, size_t el);
/* La même recherche, limitée aux produits qui couvrent toute la période du levé (mh_leve_produit_couvre). Un produit trop
 * court est laissé de côté, et effacé s'il a été téléchargé : le centre le publie de nouveau, entier. 0 : aucun jeu, et
 * dans `manque` ce qui était trop court (vide : rien de publié). `fams` nullptr : familles du Rust. */
NODISCARD int mh_survey_find_products_periode(const mh_survey_family *fams, size_t nf, mh_hdate debut, mh_hdate fin,
					      bool want_final_only, mh_survey_products *out, char *manque, size_t nm, char *err,
					      size_t el);
/* mh_survey_post_fn du hub : lance le programme `ctx` (const char *, chemin ; /proc/self/exe pour mh-ppp) avec
 * les arguments donnés, sans aucun fichier ouvert hérité. */
NODISCARD int mh_survey_post_programme(void *ctx, int argc, char *const argv[], mh_buf *raison, char *err, size_t el);

#endif
