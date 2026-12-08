/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS, fonction 3 : ROTI d'une base à partir de son flux RTCM (MSM), dans mh-qc, PROPRE AU
 * HUB C. Décode le flux (ge_feeder de c_port), choisit par satellite une paire de phases
 * (GPS L1/L2 puis L1/L5, GLONASS G1/G2, Galileo E1/E5a puis E1/E5b, BeiDou B1I/B2I puis B1I/B3I
 * puis B1C/B2a, QZSS L1/L2 puis L1/L5), rompt l'arc sur un saut de cycle, un temps de verrou qui
 * recule ou un changement de signal, calcule l'élévation (éphémérides du flux, sinon du magasin
 * commun, et position de la base) et nourrit le calcul pur de iono.h.
 */
#ifndef MH_IONO_FLUX_H
#define MH_IONO_FLUX_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "iono.h"
#include "sky.h"

typedef struct {
	gc_sat sat;
	bool a_paire;
	gc_signal s1, s2;
	bool a_lock;
	uint64_t lock1, lock2;
} mh_iono_arc;

typedef struct {
	ge_feeder feeder;
	mh_shared_nav *shared;
	bool a_station;
	double station[3];
	ge_geodetic geo;
	mh_iono_arc arcs[MH_ROTI_SATS_MAX];
	size_t narcs;
	mh_roti roti;
	bool oom;
} mh_iono_flux;

void mh_iono_flux_init(mh_iono_flux *f, double masque_deg);
void mh_iono_flux_free(mh_iono_flux *f);
/* Position de la base (ECEF, m) ; nullptr ou position nulle : inconnue. */
void mh_iono_flux_station(mh_iono_flux *f, const double *xyz);
void mh_iono_flux_partage(mh_iono_flux *f, mh_shared_nav *shared);
/* Octets du flux reçus à now_ms (heure Unix, ms). */
void mh_iono_flux_push(mh_iono_flux *f, const uint8_t *data, size_t n, int64_t now_ms);
/* Une époque déjà décodée (essais). */
void mh_iono_flux_epoque(mh_iono_flux *f, const ge_epoch_obs *e);

#endif
