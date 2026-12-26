/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Serveur hôte (crates/hub/src/api/host.rs) : constats sur le stockage et suggestions, fonctions
 * pures partagées par les routes (routes_host.c), les essais et le fuzzing.
 */
#ifndef MH_HOST_H
#define MH_HOST_H

#include <jansson.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* storage_findings : tableau de {category, level, title, detail} (nouveau). */
NODISCARD json_t *mh_host_storage_findings(const json_t *storage);
/* suggest : `last` (relevé, ou nullptr), `state`, moyennes 24 h (cpu_avg, temp_max, mem_avg,
 * swap_max, cpu_p95 ; `has[k]` faux pour None ; `avg_row` faux si fetch_optional n'a rien rendu),
 * `db`, rétention, instant présent (nanosecondes depuis 1970). Tableau de {level, title, detail} (nouveau). */
void mh_host_codes(json_t *suggestions);
NODISCARD json_t *mh_host_suggest(const json_t *last, const json_t *state, bool avg_row, const double avg[5],
				  const bool has[5], const json_t *db, int64_t retention_days, int64_t now_ns);
/* Horodate::parse_from_rfc3339 (strict, formats de chrono 0.4.45 ; seconde intercalaire lue
 * 59,999999999) en instant UTC ; faux sinon. */
NODISCARD bool mh_rfc3339_strict(const char *s, size_t n, int64_t *secs, int32_t *nanos);

/* now - at (chrono::Duration normalisée) : secondes (arrondies vers le bas) et nanosecondes. */
int64_t mh_since_secs(int64_t now_ns, int64_t secs, int32_t nanos);
int64_t mh_since_nanos(int64_t now_ns, int64_t secs, int32_t nanos);

/* PROPRE AU HUB C : sauvegardes qui n'existent que sur ce serveur (aucune copie hors machine
 * réglée, ou dernière copie hors machine trop ancienne). `inventory` : inventaire de l'agent
 * (relevé POST /api/v1/host/report) ; sa clé « backup » est l'état écrit par
 * deploy/host/rtkc-hub-backup.sh (data/host/backup.json), null si le script n'a jamais tourné.
 * Champs lus : configured, ok, remote, at_utc, offsite_configured, offsite_at_utc (dernière copie
 * hors machine réussie), offsite_max_hours (seuil, MH_HORS_MACHINE_HEURES par défaut, 1 à 8 760).
 * Rend MH_HORS_MACHINE_INCONNU (pas de clé « backup » : ancien agent ou relevé sans inventaire, rien
 * à changer), MH_HORS_MACHINE_OK (alerte à fermer) ou MH_HORS_MACHINE_ALERTE (message en français
 * dans `msg`, avec ce qu'il faut faire). */
#define MH_HORS_MACHINE_HEURES 72
#define MH_HORS_MACHINE_CLE "host:backup:offsite"
enum { MH_HORS_MACHINE_INCONNU = -1, MH_HORS_MACHINE_OK = 0, MH_HORS_MACHINE_ALERTE = 1 };
NODISCARD int mh_host_hors_machine(const json_t *inventory, int64_t now_ns, mh_buf *msg);

/* Champs propres à l'agent du hub C (data.clock, containers[].image_version, disks[].transport) :
 * montrés seulement avec « detail=c » dans la chaîne de requête `q` (n octets, q peut être nul). */
NODISCARD bool mh_host_detail_c(const char *q, size_t n);
/* Retire ces champs de `last` (relevé de l'agent), sur place. */
void mh_host_sans_detail_c(json_t *last);

#endif
