/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Âges des corrections SSR par constellation, PROPRE AU HUB C (docs/hub-c/ssr-observe.md ; critères
 * gelés : docs/hub-c/ssr-observe-criteres.md, D1 à D4). Partie pure : rien n'est lu ni écrit
 * ailleurs que dans les arguments.
 *
 * Le minimum des âges (min_age de ssr_service.c, gardé pour la parité avec le Rust) cache les
 * satellites périmés dès qu'un seul est frais. Ici, pour chaque constellation et pour l'ensemble :
 * satellites ayant une orbite ou une horloge, satellites EXPLOITABLES (orbite et horloge présentes,
 * âges au plus égaux aux seuils du moteur PPP), et pour l'orbite comme pour l'horloge : nombre,
 * médiane (moyenne des deux valeurs du milieu si le nombre est pair), p95 (rang le plus proche,
 * ⌈0,95 n⌉) et maximum, au dixième de seconde.
 *
 * Servi par mh-ssr (sources SSR, table ssr_source_ages) et par mh-poller (flux de Ginan observé).
 */
#ifndef MH_SSR_AGES_H
#define MH_SSR_AGES_H

#include <jansson.h>
#include <stddef.h>

#include "compat.h"
#include "gnss_engine/ge_ssr.h"
#include "gnss_engine/ge_time.h"

/* Clé de settings du réglage (éteint par défaut) : {"enabled": bool}. */
#define MH_SSR_AGES_CLE "ssr:ages_detail"

/* Résumé d'une série d'âges (s). `n` nul : les trois valeurs sont sans objet (0). */
typedef struct {
	size_t n;
	double mediane, p95, max;
} mh_ages_resume;

/* Trie `v` (n valeurs finies) puis le résume. */
void mh_ages_resumer(double *v, size_t n, mh_ages_resume *out);

/* Âges du magasin `st` à l'instant `now`, seuils d'exploitation `seuil_orbite_s` et
 * `seuil_horloge_s` (ceux du moteur : st->opts.max_age_orbit_s et max_age_clock_s) :
 *   {"thresholds": {"orbit_s", "clock_s"},
 *    "total": G, "constellations": {"G": G, "E": G, …}}   (constellations présentes seulement)
 * où G = {"satellites", "usable", "orbit": R, "clock": R} et R = {"n", "median_s", "p95_s",
 * "max_s"} (null si n = 0). nullptr si la mémoire manque. */
NODISCARD json_t *mh_ssr_ages_json(const ge_ssr_store *st, ge_epoch now, double seuil_orbite_s,
				   double seuil_horloge_s);

/* Satellites (orbite ou horloge) et satellites exploitables de l'ensemble, lus dans un document
 * rendu par mh_ssr_ages_json : faux si le document n'a pas cette forme. */
NODISCARD bool mh_ssr_ages_total(const json_t *doc, size_t *satellites, size_t *exploitables);

/* Lecture du réglage (valeur JSON de settings) : faux si illisible. */
NODISCARD bool mh_ssr_ages_reglage_lire(const char *txt, size_t n, bool *actif);

#endif
