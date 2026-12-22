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
 *     est montré comme un ancien calcul (« historical »), pas comme le service actuel ;
 *   - les bases qui ont servi au calcul (rôle « master » ou « aux » dans la grappe d'au moins une
 *     tuile) et leur état actuel : active, muette (aucune donnée depuis VBS_LIVE_AFTER_S), en
 *     quarantaine, archivée, ou inconnue (plus dans la table des bases). Une tuile « station
 *     virtuelle » dont aucune base du calcul n'est active n'est plus couverte par le VBS : le caster
 *     servirait la base la plus proche (« near », raison « bases_inactive ») ;
 *   - la portée : une tuile dont le centre est à plus de VBS_COVERAGE_MAX_KM (28 km par défaut :
 *     portée du moteur en base simple, docs/integration-vbs-rtkc.md) de toute base active est hors
 *     couverture (« out », raison « too_far » ; « no_active_base » s'il n'y a aucune base active
 *     de position connue). Les décisions de vbsd ne portaient aucune limite de distance ;
 *   - la mer : avec les fonds de carte déjà livrés par le hub (Natural Earth monde.json et
 *     pays/<pays>.json, ceux du milieu des rovers, rover_type.h), une tuile « station virtuelle »
 *     dont le centre tombe en mer (à plus de 4 km d'une côte : la marge du fond) ne propose plus de
 *     station virtuelle (« near », raison « sea »). Près d'une côte, ou sans fond de carte, rien ne
 *     change ; « sea_mask » dit si le fond a servi.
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
/* Défaut de VBS_COVERAGE_MAX_KM : portée du moteur en base simple. */
#define MH_VBSC_PORTEE_KM 28.0

typedef struct {
	bool enabled;		   /* interrupteur du VBS (mh_vbs_actif) */
	bool bin_ok;		   /* programme vbsd présent (mh_vbs_bin_ok) */
	const char *runtime_state; /* « state » de mh_vbs_runtime, nullptr si inconnu */
	double stale_after_s;	   /* âge au-delà duquel le calcul est périmé */
	double live_after_s;	   /* VBS_LIVE_AFTER_S : base muette au-delà */
	double max_km;		   /* VBS_COVERAGE_MAX_KM : portée au-delà de toute base active */
	/* Milieu au sol d'un point : 1 en mer, 0 terre ou côte incertaine, -1 sans fond de carte ;
	 * nullptr : pas de masque. */
	int (*mer)(double lat, double lon, void *arg);
	void *arg;
} mh_vbsc_ctx;

/*
 * `doc` : objet lu en base, {"computed_at": texte|null, "age_s": réel|null, "vbsd_feeds": entier,
 * "tiles": [{tile, clat, clon, served, reason, nearest_km, master, cluster}],
 * "bases": [{mountpoint, state, lat, lon, x_m, y_m, z_m, silent_s}]} (silent_s : secondes depuis
 * la dernière donnée, null si jamais vue ; x_m… : coordonnées de vbsd, prioritaires sur lat, lon).
 * Rend un nouvel objet (nullptr : mémoire) :
 *   {"computed_at", "age_s", "stale_after_s", "stale", "engine", "historical", "max_km", "sea_mask",
 *    "bases": [{mp, lat, lon, state, tiles}],
 *    "tiles": [{tile, status, engine_status, why, used, active_km}], "counts": {vbs, near, out}}
 * « used » : bases du calcul de la tuile (absent si aucune) ; « tiles » d'une base : nombre de
 * tuiles qu'elle a servies ; « active_km » : distance du centre de la tuile à la base active la plus
 * proche (toutes les bases actives de la table, pas seulement celles du calcul), null si aucune.
 * « engine » : "disabled", "missing", "not_observed" ou "running".
 */
NODISCARD json_t *mh_vbsc_evaluer(const json_t *doc, const mh_vbsc_ctx *x);

/* Décision de vbsd pour une tuile, comme la carte de Vigie la lisait : "vbs", "near" ou "out". */
const char *mh_vbsc_classe_moteur(const json_t *tuile);

#endif
