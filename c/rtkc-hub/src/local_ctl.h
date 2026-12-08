/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôleurs locaux de l'hôte (crates/local_control.rs, redundancy.rs) : transport privé par
 * socket Unix d'un même utilisateur, et rapport du contrôleur de redondance lu dans un fichier
 * privé. Aucun TCP, aucun shell, aucun nouvel essai : une demande, une réponse.
 */
#ifndef MH_LOCAL_CTL_H
#define MH_LOCAL_CTL_H

#include <jansson.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* local_control::request_at : socket nommée par la variable `env` (chemin absolu, dossier 0700
 * et socket 0600 du même utilisateur, aucun lien symbolique, pair du même utilisateur) ; envoie
 * `body` (JSON compact, 4 095 octets au plus, puis « \n ») et lit UNE ligne (4 096 octets au
 * plus) ; délai de 30 s. 0 et la réponse (objet avec « ok »: true, à libérer), ou -1. */
NODISCARD int mh_local_request(const char *env, const json_t *body, json_t **reply);
/* Idem, et en cas d'échec le message du Rust dans `err` (anyhow : « local control not
 * configured », « control reply missing; inspect status before retry », erreur du système
 * « Connection refused (os error 111) », message de serde_json…) ; `err` peut être nullptr.
 * Sert à hubctl, qui écrit ce message. */
NODISCARD int mh_local_request_err(const char *env, const json_t *body, json_t **reply, char *err,
				   size_t el);
/* Idem avec le corps déjà écrit (JSON compact, `tn` octets, sans le « \n » final) : un u64
 * au-delà de i64 (expected_generation) ne passe pas par jansson. */
NODISCARD int mh_local_request_text(const char *env, const char *text, size_t tn, json_t **reply,
				    char *err, size_t el);

/* redundancy::configured_status : état du contrôleur de redondance (FAILOVER_STATUS_FILE) écrit
 * comme serde écrit Status (champs dans l'ordre de la structure) dans `out`. */
void mh_redundancy_status(mh_buf *out);
/* redundancy::decode (pur ; essais et fuzzing) : rapport `raw` lu à l'instant `now_ms`. */
void mh_redundancy_decode(const char *raw, size_t n, uint64_t now_ms, mh_buf *out);
/* redundancy::read_private : 0 et le contenu (16 Kio au plus), ou -1. */
NODISCARD int mh_read_private(const char *path, mh_buf *out);

#endif
