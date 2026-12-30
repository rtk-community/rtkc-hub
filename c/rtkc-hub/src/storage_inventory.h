/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Inventaire du stockage de l'hôte (crates/storage_inventory.rs), lecture seule : disques de
 * /sys/block, volumes de mountinfo, place des données importantes, santé SMART en lecture seule
 * (smartctl -H -n standby, jamais d'auto-test ni de réveil voulu). Aucun numéro de série ni UUID.
 * Valeurs JSON (jansson) écrites ensuite comme serde_json (mh_json_dump : clés triées).
 */
#ifndef MH_STORAGE_INVENTORY_H
#define MH_STORAGE_INVENTORY_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "compat.h"

typedef struct {
	const char *label; /* « local_database_volume », « archives »… */
	char *path;        /* chemin absolu sur l'hôte */
} mh_storage_place;
/* Pour la réserve du disque seulement (mh_ha_volumes) : hors de l'inventaire. */
#define MH_PLACE_SAUVEGARDES "backups"

/* storage_inventory::collect(sys, mounts, root, important) : valeur nouvelle. */
NODISCARD json_t *mh_storage_collect(const char *sys, const char *mounts, const char *root,
				     const mh_storage_place *imp, size_t nimp);
/* enrich_smart(report, native) : smartctl lancé seulement si `native` (racine de l'hôte = « / »). */
void mh_storage_enrich_smart(json_t *report, bool native);
/* smartctl -j -H -n standby DEV lancé (lecture seule), sortie lue jusqu'à `limit` (horloge
 * monotone de mh_hf_mono) : état de santé, ou nullptr (« unknown »). `*spawned` faux si `prog`
 * ne peut pas être lancé. Le hub passe « /usr/sbin/smartctl » ; les essais, un faux programme. */
const char *mh_storage_smartctl(const char *prog, const char *dev, double limit, bool *spawned);
/* smart_health(octets, code de sortie) : « passed », « failed », « warning » ou « unknown ». */
const char *mh_storage_smart_health(const char *bytes, size_t n, int code);
/* merge_smart(report, snapshot, now). */
void mh_storage_merge_smart(json_t *report, const json_t *snapshot, uint64_t now);
/* load_host_smart(report, path) : fichier sans lien, un seul lien dur, ≤ 64 Kio, ni groupe ni
 * autres en écriture, à root ou à nous. */
void mh_storage_load_host_smart(json_t *report, const char *path);
/* kind(sys) et unescape (essais) : `out` alloué. */
const char *mh_storage_kind(const char *sysdev);
/* transport(sys) : « usb », « nvme », « mmc » ou « unknown » (propre au hub C). */
const char *mh_storage_transport(const char *sysdev);
NODISCARD char *mh_storage_unescape(const char *s);

#endif
