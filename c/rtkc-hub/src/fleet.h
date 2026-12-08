/*
 * Agent réseau du hub (crates/hub/src/fleet.rs) : rapprochement des verdicts de la surveillance
 * (base_watch, 5 dernières minutes) et des diagnostics rendus par les agents des stations
 * (télémétrie, champ `agents`, 15 dernières minutes). Une même famille de constat sur au moins
 * deux bases et 30 % des bases suivies est un « mode commun ».
 *
 * Le Rust garde le dernier calcul 30 s en mémoire (fleet::compute, rafraîchi aussi par
 * fleet::tick du poller) ; le C le garde dans le fichier « fleet-cache.json » du dossier privé du
 * hub (prive.h ; horloge monotone du système), partagé par mh-backoffice et mh-poller : une route lue moins de
 * 30 s après le passage du poller rend le même calcul que le Rust.
 */
#ifndef MH_FLEET_H
#define MH_FLEET_H

#include <jansson.h>

#include "compat.h"
#include "config.h"
#include "db.h"

#define MH_FLEET_COMMON_RATIO 0.3

/* Une ligne de base_watch (verdict, indices) et une ligne de télémétrie (agents, date). */
typedef struct {
	const char *mountpoint;
	const char *verdict;
	const json_t *evidence; /* peut être nullptr (Value::Null) */
} mh_fleet_watch;

typedef struct {
	const char *mountpoint;
	const json_t *agents; /* peut être nullptr */
	const char *at_utc;   /* to_rfc3339_opts(Secs, true), ou nullptr */
} mh_fleet_station;

/* fleet::correlate (pure) : tableau `events` et tableau `stations` (StationAgents), nouveaux ;
 * 0, ou -1 (mémoire). */
NODISCARD int mh_fleet_correlate(const mh_fleet_watch *w, size_t nw, const mh_fleet_station *s, size_t ns,
				 json_t **events, json_t **stations);

/* fleet::verdict_family */
const char *mh_fleet_verdict_family(const char *v);
/* fleet::describe : libellé, cause, niveau (libellé alloué, cause et niveau statiques). */
NODISCARD char *mh_fleet_describe(const char *family, const char **cause, const char **level);

/* fleet::compute_fresh : objet Fleet (at_utc, watched, reporting, events, stations) ; nullptr si
 * la base refuse (message dans err). */
NODISCARD json_t *mh_fleet_compute_fresh(mh_db *db, char *err, size_t el);
/* fleet::compute (cache de 30 s, voir en tête). */
NODISCARD json_t *mh_fleet_compute(mh_db *db, const mh_config *cfg, char *err, size_t el);

/* fleet::CommonMode : note par verdict de watch (« moved », « network », « equipment »,
 * « silent »), nullptr si pas de mode commun. */
typedef struct {
	char *note[4];
} mh_common_mode;
void mh_common_mode_free(mh_common_mode *c);
/* CommonMode::note */
const char *mh_common_note(const mh_common_mode *c, const char *verdict);

/* fleet::tick : calcul, cache, alertes fleet:* ; modes communs dans `out`. 0, ou -1 (err). */
NODISCARD int mh_fleet_tick(mh_db *db, const mh_config *cfg, mh_common_mode *out, char *err, size_t el);

/* fleet::station_context : nouvel objet. */
NODISCARD json_t *mh_fleet_station_context(const json_t *fleet, const char *mountpoint);

#endif
