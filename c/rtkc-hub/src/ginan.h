/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ginan en mode réseau : port de crates/hub/src/ginan.rs, partie sans base de données (le choix
 * des identifiants, la station donnée à Ginan, le rendu de stations.yaml et secret.yaml,
 * l'écriture « si changé », l'époque des positions a priori, le constat « Ginan ne publie pas »).
 *
 * Le Rust (service gnss-ssr) reste la référence ; la parité est prouvée par l'oracle Rust
 * (oracle-gnss, commandes ginan_*) et tools/compare_ginan.py (`make compare-ginan`).
 *
 * Textes : UTF-8 valide, sans octet nul (colonnes texte de PostgreSQL), terminés par un zéro.
 * Un pointeur de texte nullptr vaut None (colonne NULL).
 */
#ifndef MH_GINAN_H
#define MH_GINAN_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_time.h"

#define MH_GINAN_STATIONS_FILE "stations.yaml"
#define MH_GINAN_SECRET_FILE "secret.yaml"
#define MH_GINAN_OFF_FILE "eteint" /* Ginan éteint dans le hub : son moteur reste au repos */
#define MH_GINAN_SOURCE_NAME "ginan"
#define MH_GINAN_ALIAS "RTKC"
#define MH_GINAN_UPLOAD_USER "ginan"
#define MH_GINAN_SILENT_AFTER_S 1800
#define MH_GINAN_SILENT_ALERT "ginan:silent"

/* Réglages (ligne ssr_config) ; les textes appartiennent à l'appelant. */
typedef struct {
	bool ginan_enabled;
	const char *ginan_mountpoint;
	const char *ginan_password;	    /* nullptr : NULL */
	const char *ginan_orbit_mountpoint; /* nullptr : NULL (sortie combinée) ; "" : aucun */
	bool enabled;
	const char *output_mountpoint;
	bool eph_enabled;
	const char *eph_mountpoint;
	int32_t provider_id, solution_id;
} mh_ginan_settings;

/* Settings::orbit_mountpoint : nullptr (None), sinon le début du texte et sa longueur dans `*n`
 * (le texte pointe dans les réglages). */
const char *mh_ginan_orbit_mountpoint(const mh_ginan_settings *s, size_t *n);
/* Settings::stream_ids. */
void mh_ginan_stream_ids(const mh_ginan_settings *s, int32_t *provider, int32_t *solution);

/* pick_id : identifiant de 4 caractères libre (absent de `taken`, `nt` textes), écrit dans `out`.
 * Faux si aucun n'est libre. */
NODISCARD bool mh_ginan_pick_id(const char *identifier, const char *mountpoint, const char *const *taken, size_t nt,
				char out[5]);

/* sinex_antenna : type sur 16 caractères et radôme sur 4 (« NONE » par défaut). Faux si le nom ne
 * se lit pas. */
NODISCARD bool mh_ginan_sinex_antenna(const char *a, char out[21]);

/* Base donnée à Ginan (ginan::Base) ; les textes appartiennent à l'appelant. */
typedef struct {
	const char *mountpoint, *origin, *identifier;
	const char *ginan_id; /* nullptr : NULL */
	bool has_ref[3];
	double ref[3];
	const char *ref_frame, *ref_point, *announced_antenna, *antenna, *antenna_serial; /* nullptr : NULL */
	bool has_arp_height;
	double arp_height_m;
	const char *receiver_type; /* nullptr : NULL */
} mh_ginan_base;

/* Base prête pour Ginan (ginan::Station) ; mh_ginan_station_free libère les textes. */
typedef struct {
	char *id, *mountpoint;
	char antenna_type[21];
	char *receiver_type; /* nullptr : None */
	double apriori_itrf2020[3];
} mh_ginan_station;

void mh_ginan_station_free(mh_ginan_station *st);

/* station(b, atx, t) : 0 et la station ; 1 et la raison (Err) dans `reason` ; -1 si la mémoire
 * manque. `atx` : nullptr si aucun ANTEX. Le repère d'une base sans repère reconnu est celui de
 * REF_FRAME (ppp::frame_of). */
NODISCARD int mh_ginan_station_of(const mh_ginan_base *b, const ge_antex *atx, ge_epoch t, mh_ginan_station *out,
			       mh_buf *reason);

/* Base écartée (ginan::Skipped). */
typedef struct {
	const char *mountpoint, *reason;
} mh_ginan_skipped;

/* render_stations : ajouté à `out` (erreur collante). */
void mh_ginan_render_stations(const mh_ginan_settings *s, const char *caster, const mh_ginan_station *st, size_t ns,
			      const mh_ginan_skipped *sk, size_t nk, const char *epoch, mh_buf *out);
/* render_secret : ajouté à `out` (erreur collante) ; `password` non nul (&str en Rust). */
void mh_ginan_render_secret(const char *password, mh_buf *out);

/* write_if_changed : 1 si le fichier a été (ré)écrit, 0 s'il était déjà identique (contenu et
 * droits), -1 et errno en cas d'erreur. */
NODISCARD int mh_ginan_write_if_changed(const char *path, const char *content, size_t n, unsigned mode);

/* apriori_epoch : époque du premier jour du mois (UTC) de `now_unix_s` et son nom (AAAA-MM-JJ).
 * Hors des bornes de chrono, l'heure du système (comme Horodate::now). */
void mh_ginan_apriori_epoch(double now_unix_s, ge_epoch *t, char label[48]);

/* Instant (secondes Unix, nanosecondes de 0 à 999 999 999) ou absent. */
typedef struct {
	bool has;
	int64_t secs;
	int32_t nanos;
} mh_ginan_instant;

/* silent : faut-il signaler que Ginan ne publie pas ? */
NODISCARD bool mh_ginan_silent(bool live, mh_ginan_instant last_seen, mh_ginan_instant first_written, size_t n_stations,
			       mh_ginan_instant now);

#endif
