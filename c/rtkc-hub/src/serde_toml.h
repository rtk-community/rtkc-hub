/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture d'une structure (#[derive(Deserialize)]) dans un document TOML déjà lu (toml_de.h),
 * comme `toml::from_str::<T>` (toml 1.2.3, serde_core 1.0.229) : mêmes acceptations, même
 * première erreur (texte de serde) et même portée (clé inconnue : la clé ; valeur refusée : la
 * valeur ; champ manquant ou liste trop courte : la table ou la liste).
 *
 * Types de champs (serde.h) : STR, OPT_STR, BOOL, U16, OPT_U32, U64, OPT_U64, USIZE, OPT_USIZE,
 * F64, OPT_F64, USIZEVEC, F64X2, STRUCT, STRUCTVEC. Résultats rangés comme mh_serde_struct
 * (s/len, u, d, b, j, dv, sous-champs), sauf STRUCTVEC : chaque élément lu est rendu à `cb`
 * (sous-champs remplis, libérés après l'appel) ; f->present indique la présence du tableau.
 */
#ifndef MH_SERDE_TOML_H
#define MH_SERDE_TOML_H

#include "compat.h"
#include "serde.h"
#include "toml_de.h"

/* Élément d'un MH_T_STRUCTVEC : 0, ou -1 (mémoire) qui arrête la lecture. */
typedef int (*mh_toml_elem_cb)(const mh_field *vec, mh_field *sub, size_t nsub, void *arg);

/* 0, ou -1 et la première erreur dans *err (err->msg initialisé par l'appelant ; portée
 * renseignée si toml en donne une). Les résultats sont libérés en cas d'erreur. */
NODISCARD int mh_toml_struct(const tv *root, const char *sname, mh_field *f, size_t nf, bool deny,
			     mh_toml_elem_cb cb, void *arg, toml_err *err);

#endif
