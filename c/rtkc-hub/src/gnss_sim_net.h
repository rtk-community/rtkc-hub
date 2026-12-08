/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Commandes réseau de gnss-sim (voir gnss_sim_net.c) : source, rover, vbsd, f9p, mosaic, world.
 * Chacune tourne jusqu'à une erreur : -1 et le message de l'erreur anyhow dans `err` (le rover
 * rend 0 à la fin de sa durée). */
#ifndef MH_GNSS_SIM_NET_H
#define MH_GNSS_SIM_NET_H
#include <stddef.h>
#include <stdint.h>

#include "compat.h"

/* Profils du rover simple (`Profile`). */
typedef enum {
	MH_PROFIL_STATIQUE = 0,
	MH_PROFIL_PIETON,
	MH_PROFIL_AGRICOLE,
	MH_PROFIL_VEHICULE,
	MH_PROFIL_DRONE,
	MH_PROFIL_FIGE,
	MH_PROFIL_SAUT,
} mh_sim_profil;

/* `Profile::parse` : -1 si inconnu. */
int mh_sim_profil_parse(const char *s);
/* Écritures de `Profile::at` et `Profile::quality` (essais). */
void mh_sim_profil_at(mh_sim_profil p, double t, double *e, double *n, double *alt);
uint8_t mh_sim_profil_quality(mh_sim_profil p, double t);
/* `msm4(type, station, epoch, sats, sigs)` (charge utile, au plus 1 024 octets). */
size_t mh_sim_msm4(uint16_t msg_type, uint16_t station, uint32_t epoch, const uint8_t *sats, size_t ns,
		   const uint8_t *sigs, size_t ng, uint8_t *out, size_t cap);
/* `glonass_epoch(now_ms)`. */
uint32_t mh_sim_glonass_epoch(int64_t now_ms);

NODISCARD int mh_sim_source(const char *host, uint16_t port, const char *mount, const char *pw, double lat,
			    double lon, double h, char *err, size_t el);
NODISCARD int mh_sim_rover(const char *host, uint16_t port, const char *mount, double lat, double lon, uint64_t secs,
			   mh_sim_profil profile, char *err, size_t el);
NODISCARD int mh_sim_vbsd(uint16_t port, const char *caster_host, uint16_t caster_port, double min_km, double max_km,
			  uint64_t passthrough_s, char *err, size_t el);
/* Une connexion de la doublure de vbsd (`vbsd_client`) sur `fd`, déjà acceptée (essais, fuzz) ;
 * `fd` n'est pas fermé. */
NODISCARD int mh_sim_vbsd_session(int fd, const char *caster_host, uint16_t caster_port, double min_km,
				  double max_km, uint64_t passthrough_s, char *err, size_t el);
NODISCARD int mh_sim_raw_receiver(const char *listen, int n_kv, char *const *kv, bool mosaic, char *err, size_t el);
/* `gnss-sim caster-factice <adresse:port>` (sim_flotte/faux_caster.rs) : ne rend la main que sur
 * erreur (-1) ; meurt de SIGTERM après avoir tout libéré. */
NODISCARD int mh_sim_caster_factice(const char *adresse, char *err, size_t el);
/* Une connexion du caster factice sur `fd` (essais, fuzz), période d'envoi `periode_ms` ; rend le
 * nombre de refus. `fd` n'est pas fermé. */
int mh_sim_factice_session(int fd, int64_t periode_ms);
NODISCARD int mh_sim_world(const char *host, uint16_t port, const char *mount, const char *pw, int n_kv,
			   char *const *kv, char *err, size_t el);

#endif
