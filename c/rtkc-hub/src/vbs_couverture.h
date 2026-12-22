/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture honnête de la carte de couverture VBS, PROPRE AU HUB C (GET /api/v1/vbs/coverage/assessment,
 * routes_vbs.c ; ROUTES_C_SEUL de tools/routes_rust.py, le hub Rust répond 404). Fonction pure, sans
 * base ni fichier : la route lui passe ce qu'elle a lu.
 *
 * Les tuiles de vbs_coverage sont la décision de vbsd au moment du calcul (route Rust
 * GET /api/v1/vbs/coverage, inchangée). Cette lecture dit, en plus et sans rien réécrire :
 *   - l'âge du calcul et s'il est périmé (au-delà de VBS_COVERAGE_STALE_H heures, 12 par défaut :
 *     la boucle de mh-poller le refait au moins toutes les 6 h quand vbsd est là, deux tours
 *     manqués veulent dire que le calcul ne se refait plus) ;
 *   - l'état de vbsd vu par le hub : éteint (interrupteur), programme absent, pas vu en marche
 *     (aucun flux tiré, aucun rapport frais du moteur) ou en marche ; éteint ou absent, le calcul
 *     est montré comme un ancien calcul (« historical »), pas comme le service actuel.
 *
 * Statut de chaque tuile : « vbs » (station virtuelle), « near » (le caster sert la base la plus
 * proche) ou « out » (hors couverture). « engine_status » garde la décision de vbsd telle quelle.
 */
#ifndef MH_VBS_COUVERTURE_H
#define MH_VBS_COUVERTURE_H

#include <jansson.h>

#include "compat.h"

/* Défaut de VBS_COVERAGE_STALE_H : deux tours de 6 h de la boucle de couverture (vbs.c). */
#define MH_VBSC_PERIME_H 12.0

typedef struct {
	bool enabled;		   /* interrupteur du VBS (mh_vbs_actif) */
	bool bin_ok;		   /* programme vbsd présent (mh_vbs_bin_ok) */
	const char *runtime_state; /* « state » de mh_vbs_runtime, nullptr si inconnu */
	double stale_after_s;	   /* âge au-delà duquel le calcul est périmé */
} mh_vbsc_ctx;

/*
 * `doc` : objet lu en base, {"computed_at": texte|null, "age_s": réel|null, "vbsd_feeds": entier,
 * "tiles": [{tile, clat, clon, served, reason, nearest_km, master, cluster}]}.
 * Rend un nouvel objet (nullptr : mémoire) :
 *   {"computed_at", "age_s", "stale_after_s", "stale", "engine", "historical",
 *    "tiles": [{tile, status, engine_status, why}], "counts": {vbs, near, out}}
 * « engine » : "disabled", "missing", "not_observed" ou "running".
 */
NODISCARD json_t *mh_vbsc_evaluer(const json_t *doc, const mh_vbsc_ctx *x);

/* Décision de vbsd pour une tuile, comme la carte de Vigie la lisait : "vbs", "near" ou "out". */
const char *mh_vbsc_classe_moteur(const json_t *tuile);

#endif
