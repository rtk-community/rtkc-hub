/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Agent serveur `hub-host` (crates/hub/src/bin/hub_host.rs) : relevés de l'hôte (processeur,
 * température, mémoire, disques, réseau, conteneurs Docker, stockage) lus dans /proc, /sys et la
 * socket Docker, sans rien exécuter (sauf smartctl en lecture seule quand la racine de l'hôte est
 * « / », comme le Rust). Les actions de l'opérateur (mise à jour, nettoyage Docker, redémarrage)
 * ne sont jamais faites ici : la demande est seulement écrite dans un fichier pour le service de
 * l'hôte.
 *
 * Valeurs JSON (jansson) écrites comme serde_json (mh_json_dump : clés triées, réels de ryu).
 */
#ifndef MH_HOST_AGENT_H
#define MH_HOST_AGENT_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "storage_inventory.h"

typedef struct {
	const char *proc, *sys, *root, *state, *docker;
} mh_ha_paths;

/* Relevés précédents (processeur, réseau) et instant du dernier relevé réseau (monotone, s). */
typedef struct {
	bool has_cpu;
	uint64_t cpu_total, cpu_idle;
	bool has_net;
	uint64_t rx, tx;
	double net_t;
} mh_ha_prev;

/* parse_online_cpu_ids : tableau des numéros, ou json null. */
NODISCARD json_t *mh_ha_online_cpus(const char *text, size_t n);
/* cpu() : pourcentage (null au premier relevé) et charge à 1 min. */
void mh_ha_cpu(const mh_ha_paths *p, mh_ha_prev *prev, json_t **pct, json_t **load);
NODISCARD json_t *mh_ha_temperature(const mh_ha_paths *p);
/* meminfo()[key] : vrai et la valeur (octets, multipliée par 1 024 en boucle comme le Rust). */
NODISCARD bool mh_ha_meminfo(const mh_ha_paths *p, const char *key, uint64_t *v);
void mh_ha_memory(const mh_ha_paths *p, json_t **mem, json_t **swap);
NODISCARD json_t *mh_ha_uptime(const mh_ha_paths *p);
NODISCARD json_t *mh_ha_disks(const mh_ha_paths *p);
/* network() : débits (null au premier relevé) et interfaces ; `now` horloge monotone (s). */
void mh_ha_network(const mh_ha_paths *p, mh_ha_prev *prev, double now, json_t **rx, json_t **tx, json_t **ifaces);
NODISCARD json_t *mh_ha_throttled(const mh_ha_paths *p);
NODISCARD json_t *mh_ha_inventory(const mh_ha_paths *p);
/* read_json : valeur, ou nullptr. */
NODISCARD json_t *mh_ha_read_json(const char *dir, const char *f);

/* docker_get : requête HTTP/1.1 minimale sur la socket ; 0 et la valeur, ou -1. */
NODISCARD int mh_ha_docker_get(const mh_ha_paths *p, const char *path, json_t **out);
/* dechunk(s) : corps « chunked » réassemblé, ajouté à `out`. */
void mh_ha_dechunk(const char *s, size_t n, mh_buf *out);
/* data_mount(info, key, default) : chemin sur l'hôte (alloué) ou nullptr. */
NODISCARD char *mh_ha_data_mount(const json_t *info, const char *key, const char *dflt);
/* docker_stats : 0, les conteneurs (tableau trié par nom) et les emplacements des données (au
 * plus 256, chemins alloués), ou -1 (socket injoignable, réponse illisible). */
NODISCARD int mh_ha_docker_stats(const mh_ha_paths *p, json_t **containers, mh_storage_place **places,
				 size_t *nplaces);
/* Disques qui portent des données du hub, PROPRE AU HUB C : [{data: [noms], dev, total_bytes, free_bytes}],
 * une entrée par disque, pour l'alerte de la réserve (disque_reserve.h ; mh_check_disques du poller). */
NODISCARD json_t *mh_ha_volumes(const mh_ha_paths *p, const mh_storage_place *pl, size_t n);
void mh_ha_places_free(mh_storage_place *pl, size_t n);

/* Demande d'action de l'hôte (propre au hub C, incident du 20/12/2026 : une demande annulée dans
 * Vigie avait été exécutée). Le hub renvoie à chaque relevé l'état de la demande (« demande » :
 * objet {action, id, requested_at, not_after, requested_by} tant qu'elle est en attente, null
 * sinon). L'agent tient le fichier `request.json` du dossier d'état à cet état :
 *   - null : `request.json` et l'ancien `request` sont retirés (annulation, expiration) ;
 *   - objet : écrit une seule fois par identifiant (`dernier`, n octets), de façon atomique ;
 *     l'ancien fichier `request` (sans date, non annulable) est retiré.
 * Le script de l'hôte (deploy/host/write-host-report.py) refuse une demande expirée, d'avant son
 * installation ou déjà exécutée. Retour : 0 rien à faire, 1 écrite, 2 retirée, -1 demande
 * illisible ou erreur d'écriture (rien d'écrit ; une demande déjà écrite est retirée). */
NODISCARD int mh_ha_demande(const char *state, const json_t *demande, char *dernier, size_t n);

/* json!(f64) : null si non fini. */
NODISCARD json_t *mh_ha_real(double v);

#endif
