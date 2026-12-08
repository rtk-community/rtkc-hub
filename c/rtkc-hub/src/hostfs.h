/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Petits outils de l'agent serveur (hub_host.rs) et de l'inventaire du stockage, au comportement
 * de la bibliothèque standard de Rust : std::fs::read_to_string, Path::join, Path::components
 * (comparaisons de chemins composant par composant), str::split_whitespace, str::trim, lecture
 * des entiers et des réels (u64::from_str, f64::from_str).
 */
#ifndef MH_HOSTFS_H
#define MH_HOSTFS_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

typedef struct {
	const char *p;
	size_t n;
} mh_sl;

/* read_to_string : texte entier (UTF-8 valide), alloué et terminé, ou nullptr. */
NODISCARD char *mh_hf_read(const char *path, size_t *n);
/* Path::join(a, b) (b absolu : b) ; alloué. */
NODISCARD char *mh_hf_join(const char *a, const char *b);
/* Chemin normalisé comme Path::components le voit : « / » de tête si absolu, composants
 * ordinaires séparés par « / », « . » retirés (sauf en tête d'un chemin relatif), « .. » gardé ;
 * alloué. `count` : nombre de composants (RootDir compris). */
NODISCARD char *mh_hf_norm(const char *p, size_t *count);
/* Path::starts_with (composant par composant) sur deux chemins. */
NODISCARD bool mh_hf_starts_with(const char *p, const char *prefix);
/* Path::strip_prefix : reste (alloué, peut être vide) ou nullptr si `prefix` n'est pas un
 * préfixe composant par composant. */
NODISCARD char *mh_hf_strip_prefix(const char *p, const char *prefix);
/* Composants tous « RootDir » ou « Normal » et chemin absolu (data_mount : `ordinary`). */
NODISCARD bool mh_hf_ordinary(const char *p);

/* std::fs::canonicalize (realpath(3) sans l'extension XSI) : chemin absolu sans lien ni « . » ni
 * « .. », tous les composants existants ; alloué, ou nullptr. */
NODISCARD char *mh_hf_canonicalize(const char *p);

/* str::trim (blancs Unicode). */
mh_sl mh_hf_trim(mh_sl s);
/* str::split_whitespace : au plus `max` mots dans `w` ; rend le nombre total de mots. */
size_t mh_hf_words(mh_sl s, mh_sl *w, size_t max);
/* str::lines : ligne suivante (sans « \n » ni le « \r » qui le précède) ; faux à la fin. */
NODISCARD bool mh_hf_line(mh_sl *rest, mh_sl *line);

/* close(2) vérifié : sur un descripteur que l'on abandonne, une erreur ne laisse rien à reprendre
 * (rien n'est écrit par ces descripteurs) ; rend faux si close a échoué. */
bool mh_hf_close(int fd);
/* Horloge monotone (secondes) ; abandon si l'horloge manque (jamais sous Linux). */
double mh_hf_mono(void);
/* Horloge réelle (secondes et nanosecondes) ; abandon si elle manque. */
void mh_hf_now(int64_t *s, long *ns);

/* u64::from_str, u32::from_str (« + » permis, rien d'autre) ; faux si refusé. */
NODISCARD bool mh_hf_u64(mh_sl s, uint64_t *v);
NODISCARD bool mh_hf_u32(mh_sl s, uint32_t *v);
/* usize::from_str_radix(s, 16). */
NODISCARD bool mh_hf_hex(mh_sl s, uint64_t *v);
/* f64::from_str (inf, nan, exposant ; arrondi correct). */
NODISCARD bool mh_hf_f64(mh_sl s, double *v);

#endif
